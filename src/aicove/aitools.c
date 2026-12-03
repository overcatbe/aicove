/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The tools the model may use when a chat (or a job) has them on. The model asks for one by name
 * with its arguments (llama-server's function calling); we do it and hand back text.
 *
 *   web_search      your SearXNG (one of slynxsys's tools, searxng*), its best results: title,
 *                   address, a few words
 *   read_web_page   a page as plain text (tags, scripts and styles out), in parts of 10 000
 *                   characters; pages only (a picture or other file: it says so)
 *   make_picture    your image server (slynxsys's tools pictures*, image*, sd-*: the one that runs,
 *                   else the first), saved in the persona's folder as pictures/<when>.jpg and shown
 *                   in the chat; beside it pictures/<when>.jpg.txt: its description, shape, seed and
 *                   LoRA, to make it again (changed) from the chat. "me": the persona is in it, so its
 *                   LoRA (lora: in persona.txt) goes with it, through the server's LoRA route (the
 *                   face fix too when the server has one, --ad-model)
 *
 * A server that isn't running is started the slynxsys way (tools.c) and waited for: in the window
 * by a timer, so the window stays alive; in a job by sleeping. Everything goes through curl, as
 * the chat does; pages are fetched with a browser's name (some sites send nothing to others). */
#define _GNU_SOURCE
#include "aitools.h"
#include "history.h"
#include "../settings/tools.h"
#include "../settings/remote.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define AGENT "Mozilla/5.0 (X11; Linux x86_64; rv:140.0) Gecko/20100101 Firefox/140.0"
#define PART 10000
#define RESULTS 8

static const struct { const char *name, *size; } SHAPES[] = {
    { "wide", "1344x768" }, { "square", "1024x1024" }, { "portrait", "832x1216" }, { "landscape", "1216x832" },
};
#define N_SHAPES ((int) (sizeof SHAPES / sizeof SHAPES[0]))

/* ---- the descriptions: short ---- */
static SxJson *param(const char *type, const char *desc)
{
    SxJson *p = sx_json_new_object();
    sx_json_set(p, "type", sx_json_new_string(type));
    sx_json_set(p, "description", sx_json_new_string(desc));
    return p;
}

static SxJson *tool(const char *name, const char *desc, SxJson *props, const char *required)
{
    SxJson *f = sx_json_new_object(), *t = sx_json_new_object(), *params = sx_json_new_object(), *req = sx_json_new_array();
    sx_json_set(f, "name", sx_json_new_string(name));
    sx_json_set(f, "description", sx_json_new_string(desc));
    sx_json_set(params, "type", sx_json_new_string("object"));
    sx_json_set(params, "properties", props);
    sx_json_push(req, sx_json_new_string(required));
    sx_json_set(params, "required", req);
    sx_json_set(f, "parameters", params);
    sx_json_set(t, "type", sx_json_new_string("function"));
    sx_json_set(t, "function", f);
    return t;
}

SxJson *aitools_defs(int tools)
{
    if (!(tools & (TOOL_WEB | TOOL_PICTURES)))
        return NULL;
    SxJson *all = sx_json_new_array();
    if (tools & TOOL_WEB) {
        SxJson *q = sx_json_new_object();
        sx_json_set(q, "query", param("string", "Search words"));
        sx_json_push(all, tool("web_search", "Web search", q, "query"));
        SxJson *r = sx_json_new_object();
        sx_json_set(r, "url", param("string", "Address"));
        sx_json_set(r, "part", param("integer", "Part, from 1"));
        sx_json_push(all, tool("read_web_page", "Read a page", r, "url"));
    }
    if (tools & TOOL_PICTURES) {
        SxJson *d = sx_json_new_object(), *shape = param("string", "Shape"), *e = sx_json_new_array();
        for (int i = 0; i < N_SHAPES; i++)
            sx_json_push(e, sx_json_new_string(SHAPES[i].name));
        sx_json_set(shape, "enum", e);
        sx_json_set(d, "description", param("string", "What it shows"));
        sx_json_set(d, "shape", shape);
        sx_json_set(d, "me", param("boolean", "You're in it"));
        sx_json_push(all, tool("make_picture", "Make a picture", d, "description"));
    }
    return all;
}

/* ---- text ---- */
typedef struct {
    char *s;
    size_t len, cap;
} Buf;

static void put_n(Buf *b, const char *s, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 1024;
        while (b->len + n + 1 > cap)
            cap *= 2;
        char *t = realloc(b->s, cap);
        if (!t)
            return;
        b->s = t;
        b->cap = cap;
    }
    memcpy(b->s + b->len, s, n);
    b->len += n;
    b->s[b->len] = 0;
}

static void put(Buf *b, const char *s)
{
    put_n(b, s, strlen(s));
}

static void urlencode(const char *in, char *out, size_t n)
{
    size_t k = 0;
    for (const unsigned char *p = (const unsigned char *) in; *p && k + 4 < n; p++) {
        if (isalnum(*p) || strchr("-_.~", *p))
            out[k++] = (char) *p;
        else if (*p == ' ')
            out[k++] = '+';
        else
            k += (size_t) snprintf(out + k, n - k, "%%%02X", *p);
    }
    out[k] = 0;
}

/* a page as text: scripts, styles and tags out, a new line for blocks, entities read */
static char *page_text(const char *html)
{
    Buf b = { 0 };
    put(&b, "");
    const char *p = html;
    int space = 1;
    while (*p) {
        if (*p == '<') {
            const char *end = strchr(p, '>');
            if (!end)
                break;
            char tag[16] = "";
            int closing = p[1] == '/';
            size_t k = 0;
            for (const char *t = p + 1 + closing; isalnum((unsigned char) *t) && k < sizeof tag - 1; t++)
                tag[k++] = (char) tolower((unsigned char) *t);
            tag[k] = 0;
            if (!closing && (!strcmp(tag, "script") || !strcmp(tag, "style") || !strcmp(tag, "noscript"))) {
                char close[24];
                snprintf(close, sizeof close, "</%s", tag);
                const char *c = strcasestr(end, close);
                p = c ? strchr(c, '>') : NULL;
                if (!p)
                    break;
                p++;
                continue;
            }
            static const char *const BLOCK[] = { "p", "br", "div", "li", "tr", "h1", "h2", "h3", "h4", "h5", "h6",
                                                 "section", "article", "header", "footer", "ul", "ol", "table" };
            for (size_t i = 0; i < sizeof BLOCK / sizeof BLOCK[0]; i++)
                if (!strcmp(tag, BLOCK[i]) && b.len && b.s[b.len - 1] != '\n') {
                    put(&b, "\n");
                    space = 1;
                }
            p = end + 1;
            continue;
        }
        if (*p == '&') {
            static const struct { const char *e, *c; } ENT[] = {
                { "&amp;", "&" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&quot;", "\"" }, { "&#39;", "'" },
                { "&apos;", "'" }, { "&nbsp;", " " }, { "&ndash;", "–" }, { "&mdash;", "—" }, { "&hellip;", "…" },
            };
            int done = 0;
            for (size_t i = 0; i < sizeof ENT / sizeof ENT[0] && !done; i++)
                if (!strncmp(p, ENT[i].e, strlen(ENT[i].e))) {
                    put(&b, ENT[i].c);
                    p += strlen(ENT[i].e);
                    done = 1;
                    space = 0;
                }
            if (done)
                continue;
        }
        if (isspace((unsigned char) *p)) {
            if (!space)
                put(&b, " ");
            space = 1;
            p++;
            continue;
        }
        put_n(&b, p, 1);
        space = 0;
        p++;
    }
    return b.s ? b.s : strdup("");
}

/* part n (from 1) of a long text, whole characters */
static char *part_of(const char *text, int n)
{
    size_t len = strlen(text);
    int parts = (int) ((len + PART - 1) / PART);
    if (parts < 1)
        parts = 1;
    if (n < 1)
        n = 1;
    if (n > parts)
        n = parts;
    size_t from = (size_t) (n - 1) * PART, to = from + PART < len ? from + PART : len;
    while (from > 0 && from < len && ((unsigned char) text[from] & 0xC0) == 0x80)
        from--;
    while (to < len && ((unsigned char) text[to] & 0xC0) == 0x80)
        to++;
    char *out = malloc(to - from + 120);
    if (!out)
        return strdup("");
    snprintf(out, to - from + 120, "[part %d of %d]\n%.*s", n, parts, (int) (to - from), text + from);
    return out;
}

/* what came back isn't a page (a picture, a program, …) */
static int not_text(const char *s)
{
    const unsigned char *u = (const unsigned char *) s;
    if (!memcmp(u, "\x89PNG", 4) || !memcmp(u, "GIF8", 4) || (u[0] == 0xff && u[1] == 0xd8) ||
        !memcmp(u, "RIFF", 4) || !memcmp(u, "%PDF", 4))
        return 1;
    int bad = 0, n = 0;
    for (; u[n] && n < 512; n++)
        if (u[n] < 0x09 || (u[n] > 0x0d && u[n] < 0x20))
            bad++;
    return n && bad * 10 > n;
}

static int looks_like_file(const char *url)
{
    static const char *const EXT[] = { ".png", ".jpg", ".jpeg", ".gif", ".webp", ".svg", ".ico", ".bmp", ".avif",
                                       ".mp4", ".webm", ".mp3", ".zip", ".gz", ".pdf" };
    char path[1200];
    snprintf(path, sizeof path, "%s", url);
    path[strcspn(path, "?#")] = 0;
    size_t l = strlen(path);
    for (size_t i = 0; i < sizeof EXT / sizeof EXT[0]; i++) {
        size_t e = strlen(EXT[i]);
        if (l > e && !strcasecmp(path + l - e, EXT[i]))
            return 1;
    }
    return 0;
}

static char *search_results(const char *json)
{
    SxJson *j = sx_json_parse(json, (size_t) -1, NULL);
    SxJson *res = sx_json_get(j, "results");
    Buf b = { 0 };
    put(&b, "");
    for (int i = 0; i < (int) sx_json_len(res) && i < RESULTS; i++) {
        SxJson *r = sx_json_at(res, i);
        const char *t = sx_json_str(sx_json_get(r, "title")), *u = sx_json_str(sx_json_get(r, "url")),
                   *c = sx_json_str(sx_json_get(r, "content"));
        char line[2400];
        snprintf(line, sizeof line, "%d. %s\n%s\n%s\n\n", i + 1, t ? t : "", u ? u : "", c ? c : "");
        put(&b, line);
    }
    if (!b.len)
        put(&b, j ? "No results." : "The search didn't answer.");
    sx_json_free(j);
    return b.s;
}

/* ---- base64 (the picture comes in it) ---- */
static unsigned char *unbase64(const char *in, size_t *out_len)
{
    static int8_t T[256];
    static int ready;
    if (!ready) {
        memset(T, -1, sizeof T);
        const char *a = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; a[i]; i++)
            T[(unsigned char) a[i]] = (int8_t) i;
        ready = 1;
    }
    size_t n = strlen(in);
    unsigned char *out = malloc(n / 4 * 3 + 4);
    if (!out)
        return NULL;
    size_t k = 0;
    unsigned v = 0;
    int bits = 0;
    for (size_t i = 0; i < n; i++) {
        int8_t c = T[(unsigned char) in[i]];
        if (c < 0)
            continue;               /* = and line breaks */
        v = v << 6 | (unsigned) c;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[k++] = (unsigned char) (v >> bits & 0xff);
        }
    }
    *out_len = k;
    return out;
}

/* the picture in the server's answer into the persona's pictures/; its name ("pictures/…") into
 * rel; 0 = done */
static int save_picture(const char *json, const char *dir, char *rel, size_t n, char *err, size_t en)
{
    SxJson *j = sx_json_parse(json, (size_t) -1, NULL);
    const char *b64 = sx_json_str(sx_json_get(sx_json_at(sx_json_get(j, "data"), 0), "b64_json"));
    if (!b64)
        b64 = sx_json_str(sx_json_at(sx_json_get(j, "images"), 0));
    if (!b64) {
        const char *m = sx_json_str(sx_json_get(sx_json_get(j, "error"), "message"));
        snprintf(err, en, "%s", m ? m : "The image server sent no picture.");
        sx_json_free(j);
        return 1;
    }
    size_t len;
    unsigned char *img = unbase64(b64, &len);
    sx_json_free(j);
    if (!img || len < 16) {
        free(img);
        snprintf(err, en, "The image server sent no picture.");
        return 1;
    }
    const char *ext = img[0] == 0x89 ? "png" : "jpg";
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char stamp[40], path[1400];
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);
    for (int i = 1; i < 100; i++) {
        if (i == 1)
            snprintf(rel, n, "pictures/%s.%s", stamp, ext);
        else
            snprintf(rel, n, "pictures/%s-%d.%s", stamp, i, ext);
        snprintf(path, sizeof path, "%s/%s", dir, rel);
        if (access(path, F_OK) != 0)
            break;
    }
    sx_mkdirs_for(path, 0755);
    FILE *f = fopen(path, "wbx");
    int ok = f && fwrite(img, 1, len, f) == len;
    if (f && fclose(f) != 0)
        ok = 0;
    free(img);
    if (!ok)
        snprintf(err, en, "The picture couldn't be saved.");
    return !ok;
}

/* ---- servers: slynxsys's tools ---- */
static const char *const SEARCH_KIND[] = { "searxng", NULL };
static const char *const PICTURE_KIND[] = { "pictures", "image", "sd-", NULL };

/* where pictures are made: Settings' "pictures-from" (the chat's dropdown): "" or "here" this
 * machine (another machine's when it has none), else that machine only */
static int pictures_elsewhere(char *host, size_t n)
{
    const char *v = sx_setting_get("ai", "pictures-from");
    if (!v || !*v || !strcmp(v, "here"))
        return 0;
    snprintf(host, n, "%s", v);
    return 1;
}

/* the tool of that kind: the one that runs, else the first; 0 none */
static int find_tool(const char *const *kind, Tool *out)
{
    char host[64];
    if (kind == PICTURE_KIND && pictures_elsewhere(host, sizeof host))
        return remote_helper_tool_on(kind, host, out);
    static Tool t[TOOL_MAX];
    int nt = tools_load(t, TOOL_MAX), first = -1;
    for (int i = 0; i < nt; i++) {
        int is = 0;
        for (int k = 0; kind[k] && !is; k++)
            is = !strncmp(t[i].id, kind[k], strlen(kind[k]));
        if (!is || !*t[i].address)
            continue;
        if (first < 0)
            first = i;
        if (tool_state(&t[i]) == TOOL_RUNNING) {
            *out = t[i];
            return 1;
        }
    }
    if (first < 0)                  /* none here: another machine's (remote.c), through a tunnel */
        return remote_helper_tool(kind, out);
    *out = t[first];
    return 1;
}

static int answers(const char *addr)
{
    char url[400];
    snprintf(url, sizeof url, "%s/", addr);
    char *argv[] = { "curl", "-s", "-o", "/dev/null", "--max-time", "2", url, NULL };
    return sx_run(argv, NULL, NULL, SX_RUN_QUIET, NULL) == 0;
}

static int start_tool(const Tool *t)
{
    static Tool all[TOOL_MAX];
    int na = tools_load(all, TOOL_MAX);
    char msg[300];
    return tool_start(all, na, t, msg, sizeof msg);
}

/* ---- one call ---- */
enum { K_SEARCH, K_PAGE, K_PICTURE };

typedef struct {
    int kind;
    char url[2000];
    char *body;                     /* a POST's body (a picture), else NULL */
    char addr[300];                 /* the server it needs ("" none) */
    Tool tool;
    int have_tool;
    char dir[1024];                 /* the persona's folder (pictures go there) */
    char lora[300];                 /* a picture's LoRA and trigger ("" none) */
    char desc[4000], shape[24];
    long seed;
    int facefix;                    /* the face fix (the server's own route, when it has --ad-model) */
    char note[600];
    int part, ticks, wait_max;
    SxApp *app;
    void (*done)(char *result, const char *note, const char *picture, void *data);
    void *data;
} Call;

static long new_seed(void)
{
    static int seeded;
    if (!seeded) {
        srandom((unsigned) time(NULL) ^ (unsigned) getpid());
        seeded = 1;
    }
    return 1 + random() % 2147483646L;
}

/* a picture's request: with a LoRA the server's own route (it's the one that takes them), else the
 * OpenAI one with the seed inside the prompt (sd-server reads it there) */
static void picture_request(Call *c)
{
    const char *size = SHAPES[0].size;
    for (int i = 0; i < N_SHAPES; i++)
        if (!strcasecmp(c->shape, SHAPES[i].name))
            size = SHAPES[i].size;
    if (c->seed <= 0)
        c->seed = new_seed();
    SxJson *b = sx_json_new_object();
    int fix = c->facefix && c->have_tool && strstr(c->tool.start, "--ad-model");
    if (*c->lora || fix) {
        char file[300], trigger[200] = "", prompt[4400];
        snprintf(file, sizeof file, "%s", c->lora);
        char *sp = strchr(file, ' ');
        if (sp) {
            *sp = 0;
            snprintf(trigger, sizeof trigger, "%s", sx_trim(sp + 1));
        }
        int w = 1344, h = 768;
        sscanf(size, "%dx%d", &w, &h);
        snprintf(prompt, sizeof prompt, "%s%s%s", trigger, *trigger ? ", " : "", c->desc);
        snprintf(c->url, sizeof c->url, "%s/sdapi/v1/txt2img", c->addr);
        sx_json_set(b, "prompt", sx_json_new_string(prompt));
        sx_json_set(b, "width", sx_json_new_int(w));
        sx_json_set(b, "height", sx_json_new_int(h));
        sx_json_set(b, "steps", sx_json_new_int(8));
        sx_json_set(b, "cfg_scale", sx_json_new_double(1.0));
        sx_json_set(b, "seed", sx_json_new_int(c->seed));
        if (*c->lora) {
            SxJson *l = sx_json_new_array(), *one = sx_json_new_object();
            sx_json_set(one, "path", sx_json_new_string(file));
            sx_json_set(one, "multiplier", sx_json_new_double(1.0));
            sx_json_push(l, one);
            sx_json_set(b, "lora", l);
        }
        if (fix) {                  /* the face fix, as AIcove did */
            SxJson *fix = sx_json_new_object(), *ad = sx_json_new_object(), *args = sx_json_new_array(),
                   *scripts = sx_json_new_object();
            sx_json_set(fix, "ad_model", sx_json_new_string("face_yolov8n.safetensors"));
            sx_json_set(fix, "ad_mask_max_ratio", sx_json_new_double(0.08));
            sx_json_set(fix, "ad_denoising_strength", sx_json_new_double(0.4));
            sx_json_set(fix, "ad_inpaint_only_masked_padding", sx_json_new_int(32));
            sx_json_push(args, sx_json_new_bool(1));
            sx_json_push(args, sx_json_new_bool(0));
            sx_json_push(args, fix);
            sx_json_set(ad, "args", args);
            sx_json_set(scripts, "ADetailer", ad);
            sx_json_set(b, "alwayson_scripts", scripts);
        }
    } else {
        char prompt[4400];
        snprintf(prompt, sizeof prompt, "%s <sd_cpp_extra_args>{\"seed\": %ld}</sd_cpp_extra_args>", c->desc, c->seed);
        snprintf(c->url, sizeof c->url, "%s/v1/images/generations", c->addr);
        sx_json_set(b, "prompt", sx_json_new_string(prompt));
        sx_json_set(b, "n", sx_json_new_int(1));
        sx_json_set(b, "size", sx_json_new_string(size));
        sx_json_set(b, "output_format", sx_json_new_string("jpeg"));
        sx_json_set(b, "output_compression", sx_json_new_int(90));
    }
    free(c->body);
    c->body = sx_json_write(b, 0);
    sx_json_free(b);
    snprintf(c->note, sizeof c->note, "painting: %.500s", c->desc);
    c->kind = K_PICTURE;
    c->wait_max = 300;
}

/* what it needs: 1 ready to go, 0 not one of ours (result says why) */
static int prepare(Call *c, const char *name, const char *args, char *why, size_t wn)
{
    SxJson *a = sx_json_parse(args ? args : "{}", (size_t) -1, NULL);
    int ok = 0;
    if (!strcmp(name, "web_search")) {
        const char *q = sx_json_str(sx_json_get(a, "query"));
        char enc[900];
        c->have_tool = find_tool(SEARCH_KIND, &c->tool);
        snprintf(c->addr, sizeof c->addr, "%s", c->have_tool ? c->tool.address : "http://127.0.0.1:8081");
        urlencode(q ? q : "", enc, sizeof enc);
        snprintf(c->url, sizeof c->url, "%s/search?q=%s&format=json", c->addr, enc);
        snprintf(c->note, sizeof c->note, "searching: %s", q ? q : "");
        c->kind = K_SEARCH;
        c->wait_max = 60;
        ok = 1;
    } else if (!strcmp(name, "read_web_page")) {
        const char *u = sx_json_str(sx_json_get(a, "url"));
        c->part = (int) sx_json_int(sx_json_get(a, "part"), 1);
        c->kind = K_PAGE;
        if (!u || (strncmp(u, "http://", 7) && strncmp(u, "https://", 8))) {
            snprintf(why, wn, "Not a web address.");
        } else if (looks_like_file(u)) {
            snprintf(why, wn, "That's a file (a picture or such), not a page: it can't be read.");
        } else {
            snprintf(c->url, sizeof c->url, "%s", u);
            snprintf(c->note, sizeof c->note, "reading: %s", u);
            ok = 1;
        }
    } else if (!strcmp(name, "make_picture")) {
        const char *d = sx_json_str(sx_json_get(a, "description")), *sh = sx_json_str(sx_json_get(a, "shape"));
        int me = sx_json_is(sx_json_get(a, "me"), SX_JSON_BOOL) && sx_json_bool(sx_json_get(a, "me"), 0);
        c->have_tool = find_tool(PICTURE_KIND, &c->tool);
        if (!c->have_tool) {
            snprintf(why, wn, "There's no image server (Settings → Pictures).");
        } else if (!d || !*d) {
            snprintf(why, wn, "It needs a description.");
        } else {
            snprintf(c->addr, sizeof c->addr, "%s", c->tool.address);
            snprintf(c->desc, sizeof c->desc, "%s", d);
            if (*c->tool.remote)
                snprintf(c->note, sizeof c->note, "painting on %s …", c->tool.remote);
            remote_tool_used(&c->tool);
            snprintf(c->shape, sizeof c->shape, "%s", sh && *sh ? sh : SHAPES[0].name);
            if (!me)                /* its face only when it's in the picture */
                *c->lora = 0;
            c->facefix = *c->lora != 0;
            picture_request(c);
            ok = 1;
        }
    } else {
        snprintf(why, wn, "No tool %s here.", name);
    }
    sx_json_free(a);
    return ok;
}

/* what came back, as the model gets it; a picture's name into pic */
static char *result_of(Call *c, int code, const char *out, char *pic, size_t pn)
{
    *pic = 0;
    if (c->kind == K_SEARCH)
        return code == 0 && out ? search_results(out) : strdup("The search didn't answer.");
    if (c->kind == K_PAGE) {
        if (code != 0 || !out || !*out)
            return strdup("The page couldn't be read.");
        if (not_text(out))
            return strdup("That's a file (a picture or such), not a page: it can't be read.");
        char *text = page_text(out), *r = part_of(text, c->part);
        free(text);
        return r;
    }
    char err[400];
    if (code != 0 || !out)
        return strdup("The image server didn't answer.");
    if (save_picture(out, c->dir, pic, pn, err, sizeof err))
        return strdup(err);
    char side[1500], text[4600];        /* how it was made, beside it: to make it again */
    snprintf(side, sizeof side, "%s/%s.txt", c->dir, pic);
    snprintf(text, sizeof text, "shape: %s\nseed: %ld\nlora: %s\nfacefix: %s\nmade on: %s\n\n%s\n", c->shape, c->seed,
             c->lora, c->facefix ? "on" : "off", *c->tool.remote ? c->tool.remote : "this machine", c->desc);
    text_write(side, text);
    remote_tool_used(&c->tool);         /* its idle stop counts from the end of the picture */
    return strdup("Done: the picture is shown in the chat.");
}

static void call_free(Call *c)
{
    free(c->body);
    free(c);
}

/* ---- in the window ---- */
static void fetched(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    Call *c = data;
    char pic[200];
    char *r = result_of(c, code, out, pic, sizeof pic);
    c->done(r, c->note, *pic ? pic : NULL, c->data);
    call_free(c);
}

static void go(Call *c)
{
    char *argv_get[] = { "curl", "-sL", "--max-time", "25", "--max-filesize", "3000000", "-A", AGENT, c->url, NULL };
    char *argv_post[] = { "curl", "-s", "--max-time", "1800", "-H", "Content-Type: application/json",
                          "--data-binary", "@-", c->url, NULL };
    if (sx_run_async(c->app, c->body ? argv_post : argv_get, c->body, NULL, SX_RUN_QUIET, fetched, c) < 0) {
        c->done(strdup("The tool couldn't start."), c->note, NULL, c->data);
        call_free(c);
    }
}

static void wait_server(SxApp *app, void *data)
{
    (void) app;
    Call *c = data;
    if (answers(c->addr)) {
        go(c);
        return;
    }
    if (++c->ticks > c->wait_max) {
        c->done(strdup("The server didn't start (Settings)."), c->note, NULL, c->data);
        call_free(c);
        return;
    }
    sx_after(c->app, 1000, wait_server, c);
}

static void start_call(SxApp *app, Call *c, void (*done)(char *, const char *, const char *, void *), void *data);

void aitools_run(SxApp *app, const char *dir, const char *lora, const char *name, const char *args,
                 void (*done)(char *result, const char *note, const char *picture, void *data), void *data)
{
    Call *c = calloc(1, sizeof *c);
    char why[400] = "";
    if (!c) {
        done(strdup("No memory."), "", NULL, data);
        return;
    }
    snprintf(c->dir, sizeof c->dir, "%s", dir ? dir : "");
    snprintf(c->lora, sizeof c->lora, "%s", lora ? lora : "");
    if (!prepare(c, name, args, why, sizeof why)) {
        done(strdup(why), c->note, NULL, data);
        call_free(c);
        return;
    }
    start_call(app, c, done, data);
}

static void start_call(SxApp *app, Call *c, void (*done)(char *, const char *, const char *, void *), void *data)
{
    c->app = app;
    c->done = done;
    c->data = data;
    if (*c->addr && !answers(c->addr)) {   /* its server first: started, then waited for */
        if (!c->have_tool) {
            done(strdup("The server for it isn't there (Settings)."), c->note, NULL, data);
            call_free(c);
            return;
        }
        start_tool(&c->tool);
        sx_after(app, 1000, wait_server, c);
        return;
    }
    go(c);
}

/* ---- in a job: the same, waiting ---- */
char *aitools_run_now(const char *dir, const char *lora, const char *name, const char *args, char *picture, size_t pn)
{
    Call c = { 0 };
    char why[400] = "";
    *picture = 0;
    snprintf(c.dir, sizeof c.dir, "%s", dir ? dir : "");
    snprintf(c.lora, sizeof c.lora, "%s", lora ? lora : "");
    if (!prepare(&c, name, args, why, sizeof why))
        return strdup(why);
    if (*c.addr && !answers(c.addr)) {
        if (!c.have_tool) {
            free(c.body);
            return strdup("The server for it isn't there.");
        }
        start_tool(&c.tool);
        int up = 0;
        for (int i = 0; i < c.wait_max && !up; i++) {
            sleep(1);
            up = answers(c.addr);
        }
        if (!up) {
            free(c.body);
            return strdup("The server didn't start.");
        }
    }
    char *argv_get[] = { "curl", "-sL", "--max-time", "25", "--max-filesize", "3000000", "-A", AGENT, c.url, NULL };
    char *argv_post[] = { "curl", "-s", "--max-time", "1800", "-H", "Content-Type: application/json",
                          "--data-binary", "@-", c.url, NULL };
    char *out = NULL;
    int code = sx_run(c.body ? argv_post : argv_get, c.body, NULL, SX_RUN_QUIET, &out);
    char *r = result_of(&c, code, out, picture, pn);
    sx_run_free(out);
    free(c.body);
    return r;
}

/* ---- a picture again, its settings changed (the picture window) ---- */
void aitools_picture(SxApp *app, const char *dir, const char *desc, const char *shape, long seed, const char *lora,
                     int facefix, void (*done)(char *result, const char *note, const char *picture, void *data),
                     void *data)
{
    Call *c = calloc(1, sizeof *c);
    if (!c) {
        done(strdup("No memory."), "", NULL, data);
        return;
    }
    c->have_tool = find_tool(PICTURE_KIND, &c->tool);
    if (!c->have_tool) {
        free(c);
        done(strdup("There's no image server (Settings → Pictures)."), "", NULL, data);
        return;
    }
    snprintf(c->dir, sizeof c->dir, "%s", dir);
    snprintf(c->addr, sizeof c->addr, "%s", c->tool.address);
    snprintf(c->desc, sizeof c->desc, "%s", desc);
    snprintf(c->shape, sizeof c->shape, "%s", shape && *shape ? shape : SHAPES[0].name);
    snprintf(c->lora, sizeof c->lora, "%s", lora ? lora : "");
    c->seed = seed;
    c->facefix = facefix;
    picture_request(c);
    start_call(app, c, done, data);
}

int aitools_picture_info(const char *dir, const char *picture, char *desc, size_t dn, char *shape, size_t sn,
                         long *seed, char *lora, size_t ln)
{
    char path[1500];
    snprintf(path, sizeof path, "%s/%s.txt", dir, picture);
    FILE *f = fopen(path, "re");
    *desc = *shape = *lora = 0;
    *seed = 0;
    if (!f)
        return 0;
    char line[1200];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        if (!*line)
            break;
        if (!strncmp(line, "shape:", 6))
            snprintf(shape, sn, "%s", sx_trim(line + 6));
        else if (!strncmp(line, "seed:", 5))
            *seed = atol(line + 5);
        else if (!strncmp(line, "lora:", 5))
            snprintf(lora, ln, "%s", sx_trim(line + 5));
    }
    size_t k = fread(desc, 1, dn - 1, f);
    desc[k] = 0;
    sx_trim(desc);
    fclose(f);
    return 1;
}
