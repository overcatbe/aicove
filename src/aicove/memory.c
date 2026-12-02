/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The story memory, as AIcove's writing.py (and its Remember worker) keeps it:
 *   bible/chapters/c001.md   the archivist's note on a chapter: summary, characters, facts, threads, time
 *   bible/cast.md            the characters, made from all the notes
 *   bible/threads.md         open and closed threads, made from all the notes
 *   bible/style.md           yours only: what the writing is going for
 *   bible/plans.md           yours only: where the story is going
 *   bible/.model/            what the model last wrote, to see what you changed
 *   bible/index.json         per note: the hash of the chapter it was made from, whether you locked it;
 *                            per made page the sections you locked
 * A note or section you edit is locked: reading again never overwrites it. The archivist has no
 * persona and records what happens plainly. Same files as AIcove's. */
#define _GNU_SOURCE
#include "memory.h"
#include "stream.h"
#include "app.h"
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "memory_texts.h"

const char *const MEM_PAGE_FILES[MEM_PAGES] = { "style.md", "cast.md", "threads.md", "plans.md" };
const char *const MEM_PAGE_NAMES[MEM_PAGES] = { N_("Style (yours)"), N_("Cast"), N_("Threads"), N_("Plans (yours)") };

/* ---- SHA-1 (for chapter_hash: the first 16 hex of the stripped chapter's) ---- */
typedef struct {
    uint32_t h[5];
    uint64_t len;
    unsigned char buf[64];
    size_t n;
} Sha1;

static uint32_t rol(uint32_t x, int k) { return x << k | x >> (32 - k); }

static void sha1_block(Sha1 *s, const unsigned char *b)
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t) b[4 * i] << 24 | (uint32_t) b[4 * i + 1] << 16 | (uint32_t) b[4 * i + 2] << 8 | b[4 * i + 3];
    for (int i = 16; i < 80; i++)
        w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = s->h[0], bb = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)
            f = (bb & c) | (~bb & d), k = 0x5a827999;
        else if (i < 40)
            f = bb ^ c ^ d, k = 0x6ed9eba1;
        else if (i < 60)
            f = (bb & c) | (bb & d) | (c & d), k = 0x8f1bbcdc;
        else
            f = bb ^ c ^ d, k = 0xca62c1d6;
        uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d, d = c, c = rol(bb, 30), bb = a, a = t;
    }
    s->h[0] += a, s->h[1] += bb, s->h[2] += c, s->h[3] += d, s->h[4] += e;
}

static void sha1_hex(const char *data, size_t n, char out[41])
{
    Sha1 s = { { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0 }, 0, { 0 }, 0 };
    for (size_t i = 0; i < n; i++) {
        s.buf[s.n++] = (unsigned char) data[i];
        if (s.n == 64) {
            sha1_block(&s, s.buf);
            s.n = 0;
        }
    }
    uint64_t bits = (uint64_t) n * 8;
    s.buf[s.n++] = 0x80;
    if (s.n > 56) {
        while (s.n < 64)
            s.buf[s.n++] = 0;
        sha1_block(&s, s.buf);
        s.n = 0;
    }
    while (s.n < 56)
        s.buf[s.n++] = 0;
    for (int i = 7; i >= 0; i--)
        s.buf[s.n++] = (unsigned char) (bits >> (8 * i));
    sha1_block(&s, s.buf);
    for (int i = 0; i < 5; i++)
        snprintf(out + 8 * i, 9, "%08x", s.h[i]);
}

/* sha1 of the text stripped (Python's str.strip: whitespace both ends), 16 hex */
static void chapter_hash(const char *text, char out[17])
{
    const char *a = text;
    while (*a && isspace((unsigned char) *a))
        a++;
    size_t n = strlen(a);
    while (n && isspace((unsigned char) a[n - 1]))
        n--;
    char full[41];
    sha1_hex(a, n, full);
    memcpy(out, full, 16);
    out[16] = 0;
}

/* ---- files ---- */
static void bible_dir(const WrProject *p, char *out, size_t n)
{
    char d[1100];
    wr_folder(p->id, d, sizeof d);
    snprintf(out, n, "%s/bible", d);
}

static void bible_path(const WrProject *p, const char *name, char *out, size_t n)
{
    char d[1200];
    bible_dir(p, d, sizeof d);
    snprintf(out, n, "%s/%s", d, name);
}

static char *read_all(const char *path)
{
    FILE *f = fopen(path, "re");
    if (!f)
        return strdup("");
    char *s = NULL;
    size_t cap = 0;
    ssize_t got = getdelim(&s, &cap, '\0', f);
    fclose(f);
    if (got < 0) {
        free(s);
        return strdup("");
    }
    return s;
}

static void write_page(const char *path, const char *text)    /* its end trimmed, one newline */
{
    if (sx_mkdirs_for(path, 0755))
        return;
    char tmp[1400];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "we");
    if (!f)
        return;
    size_t n = strlen(text);
    while (n && isspace((unsigned char) text[n - 1]))
        n--;
    fwrite(text, 1, n, f);
    fputc('\n', f);
    if (fclose(f) == 0)
        rename(tmp, path);
    else
        unlink(tmp);
}

char *mem_read(const WrProject *p, const char *name)
{
    char path[1300];
    bible_path(p, name, path, sizeof path);
    return read_all(path);
}

static SxJson *read_index(const WrProject *p)
{
    char path[1300];
    bible_path(p, "index.json", path, sizeof path);
    SxJson *j = sx_json_read_file(path, NULL);
    if (!j || !sx_json_is(j, SX_JSON_OBJECT)) {
        sx_json_free(j);
        j = sx_json_new_object();
    }
    if (!sx_json_get(j, "notes"))
        sx_json_set(j, "notes", sx_json_new_object());
    if (!sx_json_get(j, "locked"))
        sx_json_set(j, "locked", sx_json_new_object());
    return j;
}

static void write_index(const WrProject *p, SxJson *j)
{
    char path[1300], tmp[1400];
    bible_path(p, "index.json", path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (sx_mkdirs_for(path, 0755))
        return;
    if (sx_json_write_file(tmp, j, 1) == 0)
        rename(tmp, path);
    else
        unlink(tmp);
}

static int note_state_in(const WrProject *p, SxJson *index, const char *file, const char *text)
{
    SxJson *e = sx_json_get(sx_json_get(index, "notes"), file);
    char path[1300], name[64];
    snprintf(name, sizeof name, "chapters/%s", file);
    bible_path(p, name, path, sizeof path);
    struct stat st;
    if (!e || stat(path, &st))
        return MEM_NONE;
    if (sx_json_bool(sx_json_get(e, "locked"), 0))
        return MEM_LOCKED;
    char h[17];
    chapter_hash(text ? text : "", h);
    return !strcmp(sx_json_str_or(sx_json_get(e, "hash"), ""), h) ? MEM_OK : MEM_OUTDATED;
}

int mem_state(const WrProject *p, const char *file, const char *chapter_text)
{
    SxJson *index = read_index(p);
    int s = note_state_in(p, index, file, chapter_text);
    sx_json_free(index);
    return s;
}

int mem_any(const WrProject *p)
{
    for (int i = 0; i < p->n; i++) {
        char name[64], path[1300];
        snprintf(name, sizeof name, "chapters/%s", p->ch[i].file);
        bible_path(p, name, path, sizeof path);
        struct stat st;
        if (!stat(path, &st))
            return 1;
    }
    return 0;
}

/* ---- sections: a page as "## " sections (the part before the first: heading "") ---- */
typedef struct {
    char *head, *body;
} Sec;

static char *trimmed(const char *s, size_t n)
{
    while (n && isspace((unsigned char) *s))
        s++, n--;
    while (n && isspace((unsigned char) s[n - 1]))
        n--;
    return strndup(s, n);
}

static int sections(const char *text, Sec **out)
{
    int n = 0, cap = 8;
    Sec *v = malloc(sizeof *v * (size_t) cap);
    const char *head = "", *body = text;
    size_t hl = 0;
    for (const char *l = text;; ) {
        const char *e = strchr(l, '\n');
        int is_head = !strncmp(l, "## ", 3);
        if (is_head || !l[0] || !e) {
            if (is_head || !e) {
                const char *body_end = is_head ? l : l + strlen(l);
                if (v) {
                    char *h = trimmed(head, hl), *b = trimmed(body, (size_t) (body_end - body));
                    if (*h || *b) {
                        if (n == cap) {
                            Sec *t = realloc(v, sizeof *t * (size_t) (cap *= 2));
                            if (t)
                                v = t;
                        }
                        v[n].head = h;
                        v[n].body = b;
                        n++;
                    } else {
                        free(h);
                        free(b);
                    }
                }
                if (!is_head)
                    break;
                head = l;
                hl = e ? (size_t) (e - l) : strlen(l);
                body = e ? e + 1 : l + hl;
                if (!e) {                   /* a heading as the last line */
                    char *h = trimmed(head, hl);
                    if (v && n < cap) {
                        v[n].head = h;
                        v[n].body = strdup("");
                        n++;
                    } else {
                        free(h);
                    }
                    break;
                }
            }
        }
        if (!e)
            break;
        l = e + 1;
    }
    *out = v;
    return n;
}

static void secs_free(Sec *s, int n)
{
    for (int i = 0; s && i < n; i++) {
        free(s[i].head);
        free(s[i].body);
    }
    free(s);
}

/* one letter lowercased (UTF-8, as Python's lower for Latin, Greek, Cyrillic); its bytes into o */
static size_t lower_utf8(const char *s, char *o, size_t *used)
{
    const unsigned char *u = (const unsigned char *) s;
    unsigned c;
    size_t n;
    if (u[0] < 0x80) {
        o[0] = (char) tolower(u[0]);
        *used = 1;
        return 1;
    }
    n = u[0] >= 0xf0 ? 4 : u[0] >= 0xe0 ? 3 : 2;
    c = n == 4 ? u[0] & 7 : n == 3 ? u[0] & 15 : u[0] & 31;
    for (size_t k = 1; k < n; k++) {
        if ((u[k] & 0xc0) != 0x80) {    /* broken: as it is */
            o[0] = (char) u[0];
            *used = 1;
            return 1;
        }
        c = c << 6 | (u[k] & 63);
    }
    *used = n;
    if ((c >= 0xc0 && c <= 0xde && c != 0xd7) || (c >= 0x391 && c <= 0x3ab && c != 0x3a2) || (c >= 0x410 && c <= 0x42f))
        c += 0x20;
    else if (c >= 0x400 && c <= 0x40f)
        c += 0x50;
    else if (c >= 0x100 && c <= 0x17f && c != 0x130 && c != 0x138 && c != 0x149 && c != 0x17f &&
             (((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17e)) ? (c & 1) : !(c & 1)) && c != 0x178)
        c += 1;
    if (c < 0x800) {
        o[0] = (char) (0xc0 | c >> 6);
        o[1] = (char) (0x80 | (c & 63));
        return 2;
    }
    if (c < 0x10000) {
        o[0] = (char) (0xe0 | c >> 12);
        o[1] = (char) (0x80 | (c >> 6 & 63));
        o[2] = (char) (0x80 | (c & 63));
        return 3;
    }
    o[0] = (char) (0xf0 | c >> 18);
    o[1] = (char) (0x80 | (c >> 12 & 63));
    o[2] = (char) (0x80 | (c >> 6 & 63));
    o[3] = (char) (0x80 | (c & 63));
    return 4;
}

/* a section's name without what's in brackets, lowercased */
static char *key_of(const char *head)
{
    const char *h = strlen(head) > 3 ? head + 3 : "";
    char *o = malloc(strlen(h) * 2 + 4), *p = o;
    if (!o)
        return strdup("");
    for (const char *s = h; *s;) {
        if (*s == '(') {                /* \s*\(.*?\) away */
            while (p > o && isspace((unsigned char) p[-1]))
                p--;
            const char *c = strchr(s, ')');
            if (c) {
                s = c + 1;
                continue;
            }
        }
        size_t used;
        p += lower_utf8(s, p, &used);
        s += used;
    }
    *p = 0;
    char *t = trimmed(o, strlen(o));
    free(o);
    return t;
}

static char *join_secs(Sec *s, int n)
{
    size_t cap = 1;
    for (int i = 0; i < n; i++)
        cap += strlen(s[i].head) + strlen(s[i].body) + 4;
    char *o = calloc(1, cap);
    for (int i = 0; o && i < n; i++) {
        if (!*s[i].head && !*s[i].body)
            continue;
        char *part = NULL;
        if (asprintf(&part, "%s%s%s", s[i].head, *s[i].head ? "\n" : "", s[i].body) < 0)
            continue;
        char *t = trimmed(part, strlen(part));
        if (*o)
            strcat(o, "\n\n");
        strcat(o, t);
        free(t);
        free(part);
    }
    return o;
}

static int in_list(SxJson *list, const char *k)
{
    for (size_t i = 0; i < sx_json_len(list); i++)
        if (!strcmp(sx_json_str_or(sx_json_at(list, i), ""), k))
            return 1;
    return 0;
}

/* page with update's sections put in (same name: replaced, new: at the end); locked ones stay */
static char *merge_sections(const char *page, const char *update, SxJson *locked)
{
    Sec *have, *up;
    int nh = sections(page, &have), nu = sections(update, &up);
    Sec *all = realloc(have, sizeof *all * (size_t) (nh + nu + 1));
    if (!all) {
        secs_free(have, nh);
        secs_free(up, nu);
        return strdup(page);
    }
    have = all;
    for (int i = 0; i < nu; i++) {
        if (!*up[i].head)
            continue;
        char *k = key_of(up[i].head);
        if (in_list(locked, k)) {
            free(k);
            continue;
        }
        int at = -1;
        for (int j = 0; j < nh && at < 0; j++)
            if (*have[j].head) {
                char *kj = key_of(have[j].head);
                if (!strcmp(kj, k))
                    at = j;
                free(kj);
            }
        free(k);
        if (at >= 0) {
            free(have[at].head);
            free(have[at].body);
            have[at] = up[i];
        } else {
            have[nh++] = up[i];
        }
        up[i].head = up[i].body = NULL;
    }
    char *o = join_secs(have, nh);
    secs_free(have, nh);
    for (int i = 0; i < nu; i++) {
        free(up[i].head);
        free(up[i].body);
    }
    free(up);
    return o;
}

/* a page the model just made, with your locked sections in place of its versions */
static char *merge_locked(const WrProject *p, const char *name, const char *made, SxJson *index)
{
    SxJson *locked = sx_json_get(sx_json_get(index, "locked"), name);
    if (!sx_json_len(locked))
        return strdup(made);
    char *page = mem_read(p, name);
    Sec *mine, *m;
    int nmine = sections(page, &mine), nm = sections(made, &m);
    free(page);
    int *done = calloc((size_t) (nmine + 1), sizeof *done);
    Sec *out = calloc((size_t) (nm + nmine + 1), sizeof *out);
    int no = 0;
    for (int i = 0; out && i < nm; i++) {
        char *k = *m[i].head ? key_of(m[i].head) : NULL;
        int used = 0;
        if (k && in_list(locked, k))
            for (int j = 0; j < nmine && !used; j++)
                if (*mine[j].head) {
                    char *kj = key_of(mine[j].head);
                    if (!strcmp(kj, k)) {
                        out[no++] = mine[j];
                        done[j] = used = 1;
                    }
                    free(kj);
                }
        if (!used)
            out[no++] = m[i];
        free(k);
    }
    for (int j = 0; out && j < nmine; j++)          /* locked ones the model left out: at the end */
        if (!done[j] && *mine[j].head) {
            char *kj = key_of(mine[j].head);
            if (in_list(locked, kj))
                out[no++] = mine[j], done[j] = 1;
            free(kj);
        }
    char *o = out ? join_secs(out, no) : strdup(made);
    free(out);
    free(done);
    secs_free(mine, nmine);
    secs_free(m, nm);
    return o;
}

void mem_save_by_user(const WrProject *p, const char *name, const char *text)
{
    char path[1300], model_name[300];
    bible_path(p, name, path, sizeof path);
    write_page(path, text);
    snprintf(model_name, sizeof model_name, ".model/%s", name);
    char *model = mem_read(p, model_name);
    SxJson *index = read_index(p);
    if (!strncmp(name, "chapters/", 9)) {
        const char *file = name + 9;
        SxJson *notes = sx_json_get(index, "notes"), *e = sx_json_get(notes, file);
        if (!e) {
            e = sx_json_new_object();
            sx_json_set(e, "hash", sx_json_new_string(""));
            sx_json_set(notes, file, e);
            e = sx_json_get(notes, file);
        }
        char *a = trimmed(text, strlen(text)), *b = trimmed(model, strlen(model));
        sx_json_set(e, "locked", sx_json_new_bool(strcmp(a, b) != 0));
        free(a);
        free(b);
    } else if (!strcmp(name, "cast.md") || !strcmp(name, "threads.md")) {
        Sec *t, *mo;
        int nt = sections(text, &t), nm = sections(model, &mo);
        SxJson *list = sx_json_new_array();
        for (int i = 0; i < nt; i++) {
            if (!*t[i].head)
                continue;
            char *k = key_of(t[i].head);
            const char *theirs = NULL;
            for (int j = 0; j < nm && !theirs; j++)
                if (*mo[j].head) {
                    char *kj = key_of(mo[j].head);
                    if (!strcmp(kj, k))
                        theirs = mo[j].body;
                    free(kj);
                }
            if (!theirs || strcmp(theirs, t[i].body))
                sx_json_push(list, sx_json_new_string(k));
            free(k);
        }
        sx_json_set(sx_json_get(index, "locked"), name, list);
        secs_free(t, nt);
        secs_free(mo, nm);
    }
    write_index(p, index);
    sx_json_free(index);
    free(model);
}

void mem_unlock(const WrProject *p, const char *name)
{
    SxJson *index = read_index(p);
    if (!strncmp(name, "chapters/", 9)) {
        SxJson *e = sx_json_get(sx_json_get(index, "notes"), name + 9);
        if (e) {
            sx_json_set(e, "locked", sx_json_new_bool(0));
            sx_json_set(e, "hash", sx_json_new_string(""));    /* made again next time */
        }
    } else {
        sx_json_set(sx_json_get(index, "locked"), name, sx_json_new_array());
    }
    write_index(p, index);
    sx_json_free(index);
}

/* ---- the notes as one text ---- */
static int title_like_chapter(const char *t)  /* (chapter|kapitel|prolog|epilog|part|teil)\b */
{
    static const char *const W[] = { "chapter", "kapitel", "prolog", "epilog", "part", "teil" };
    for (int i = 0; i < 6; i++) {
        size_t k = strlen(W[i]);
        if (!strncasecmp(t, W[i], k) && !(isalnum((unsigned char) t[k]) || t[k] == '_'))
            return 1;
    }
    return 0;
}

/* only "### Summary" and "### Facts" with their text (else the first 600 characters) */
static char *short_note(const char *note)
{
    size_t cap = strlen(note) + 2;
    char *o = calloc(1, cap);
    if (!o)
        return strdup(note);
    for (const char *s = strstr(note, "### "); s; s = strstr(s + 1, "\n### ")) {
        const char *h = *s == '\n' ? s + 1 : s;
        if (strncmp(h, "### Summary", 11) && strncmp(h, "### Facts", 9))
            continue;
        const char *e = strstr(h + 4, "\n### ");
        size_t n = e ? (size_t) (e - h) : strlen(h);
        char *part = trimmed(h, n);
        if (*o)
            strcat(o, "\n");
        strcat(o, part);
        free(part);
    }
    if (!*o) {
        free(o);
        size_t k = 0, chars = 0;
        while (note[k] && chars < 600) {
            k++;
            while (note[k] && ((unsigned char) note[k] & 0xc0) == 0x80)
                k++;
            chars++;
        }
        return strndup(note, k);
    }
    return o;
}

static char *notes_text(const WrProject *p, const char *upto, int shrt, const char *before)
{
    size_t cap = 1;
    char **parts = calloc((size_t) (p->n + 1), sizeof *parts);
    int np = 0;
    for (int i = 0; parts && i < p->n; i++) {
        const char *file = p->ch[i].file;
        if (before && !strcmp(file, before))
            break;
        char name[64];
        snprintf(name, sizeof name, "chapters/%s", file);
        char *raw = mem_read(p, name), *note = trimmed(raw, strlen(raw));
        free(raw);
        if (!*note) {
            free(note);
            continue;
        }
        if (shrt) {
            char *s = short_note(note);
            free(note);
            note = s;
        }
        char *text = wr_chapter(p, file), fallback[32], title[300], full[400];
        snprintf(fallback, sizeof fallback, "Chapter %d", i + 1);
        wr_title_of(text ? text : "", fallback, title, sizeof title);
        free(text);
        if (title_like_chapter(title))
            snprintf(full, sizeof full, "%s", title);
        else
            snprintf(full, sizeof full, "Chapter %d: %s", i + 1, title);
        if (asprintf(&parts[np], "## %s%s\n%s", full, upto && !strcmp(file, upto) ? " (the chapter open now)" : "", note) >= 0)
            cap += strlen(parts[np++]) + 2;
        free(note);
    }
    char *o = calloc(1, cap);
    for (int i = 0; i < np; i++) {
        if (o) {
            if (*o)
                strcat(o, "\n\n");
            strcat(o, parts[i]);
        }
        free(parts[i]);
    }
    free(parts);
    return o ? o : strdup("");
}

/* ---- the cast for a request: the people named in the text ---- */
static int name_char(const char *s)    /* [\w'’-] at s */
{
    unsigned char c = (unsigned char) *s;
    return isalnum(c) || c == '_' || c == '\'' || c == '-' || c >= 0x80;
}

static int named_in(const char *name, const char *text)
{
    size_t k = strlen(name);
    if (!k)
        return 0;
    for (const char *s = strstr(text, name); s; s = strstr(s + 1, name)) {
        int before = s > text && name_char(s - 1) && !(((unsigned char) s[-1] & 0xc0) == 0x80 && 0);
        if (s > text && ((unsigned char) s[-1] & 0xc0) == 0x80) {     /* the end of a multibyte letter */
            before = 1;
            if (s - text >= 3 && !memcmp(s - 3, "’", 3))
                before = 1;
        }
        int after = name_char(s + k);
        if (!before && !after)
            return 1;
    }
    return 0;
}

typedef struct {
    char label[200];
    char names[16][200];
    int nn;
    int sec;                            /* its section */
    int line;                           /* its line in it (-1: the section is the entry) */
} Entry;

static void names_in(Entry *e)
{
    char entry[200];
    snprintf(entry, sizeof entry, "%s", e->label);
    sx_trim(entry);
    size_t l = strlen(entry);
    if (l && entry[l - 1] == ':')
        entry[--l] = 0;
    e->nn = 0;
#define ADD(s) do { if (*(s) && e->nn < 16) { int dup = 0; for (int q = 0; q < e->nn; q++) dup |= !strcmp(e->names[q], (s)); \
        if (!dup) snprintf(e->names[e->nn++], 200, "%s", (s)); } } while (0)
    ADD(entry);
    char plain[200] = "";
    size_t pl = 0;
    for (const char *s = entry; *s;) {
        if (*s == '(') {
            const char *c = strchr(s, ')');
            if (c) {
                char in[120];
                snprintf(in, sizeof in, "%.*s", (int) (c - s - 1), s + 1);
                sx_trim(in);
                ADD(in);
                s = c + 1;
                continue;
            }
        }
        if (pl + 1 < sizeof plain)
            plain[pl++] = *s;
        s++;
    }
    plain[pl] = 0;
    sx_trim(plain);
    ADD(plain);
    for (const char *s = plain; *s;) {      /* each capitalised word */
        while (*s && !name_char(s))
            s++;
        const char *w = s;
        while (*s && name_char(s))
            s++;
        if (s > w && isupper((unsigned char) *w)) {
            char word[120];
            snprintf(word, sizeof word, "%.*s", (int) (s - w), w);
            ADD(word);
        }
    }
#undef ADD
}

static char *cast_for(const char *cast, const char *text)
{
    Sec *s;
    int ns = sections(cast, &s);
    Entry *en = calloc((size_t) (ns * 16 + 1), sizeof *en);
    int ne = 0;
    for (int i = 0; en && i < ns; i++) {
        if (!*s[i].head)
            continue;
        int subs = 0, line = 0;
        for (const char *l = s[i].body; *l; line++) {         /* "**Name:**" lines under it */
            const char *e = strchr(l, '\n');
            size_t n = e ? (size_t) (e - l) : strlen(l);
            if (n > 4 && !strncmp(l, "**", 2) && ne < ns * 16) {
                const char *z = strstr(l + 2, "**");
                if (z && z < l + n && z > l + 2) {
                    snprintf(en[ne].label, sizeof en[ne].label, "%.*s", (int) (z - l - 2), l + 2);
                    size_t ll = strlen(en[ne].label);
                    if (ll && en[ne].label[ll - 1] == ':')
                        en[ne].label[ll - 1] = 0;
                    en[ne].sec = i;
                    en[ne].line = line;
                    names_in(&en[ne++]);
                    subs++;
                }
            }
            if (!e)
                break;
            l = e + 1;
        }
        if (!subs) {
            snprintf(en[ne].label, sizeof en[ne].label, "%s", s[i].head + 3);
            en[ne].sec = i;
            en[ne].line = -1;
            names_in(&en[ne++]);
        }
    }
    if (!ne) {
        free(en);
        secs_free(s, ns);
        return strdup(cast);
    }
    /* a name part two entries share counts for neither */
    int *want = calloc((size_t) ne, sizeof *want);
    for (int i = 0; want && i < ne; i++)
        for (int k = 0; k < en[i].nn && !want[i]; k++) {
            int count = 0;
            for (int j = 0; j < ne; j++)
                for (int q = 0; q < en[j].nn; q++)
                    count += !strcmp(en[j].names[q], en[i].names[k]);
            if (count == 1 && named_in(en[i].names[k], text))
                want[i] = 1;
        }
    size_t cap = strlen(cast) + 2;
    char *o = calloc(1, cap);
    for (int i = 0; o && want && i < ns; i++) {
        if (!*s[i].head) {                  /* the part before the first entry */
            if (*s[i].body) {
                if (*o)
                    strcat(o, "\n\n");
                strcat(o, s[i].body);
            }
            continue;
        }
        int whole = 0, any = 0;
        for (int j = 0; j < ne; j++)
            if (en[j].sec == i && want[j]) {
                any = 1;
                whole |= en[j].line < 0;
            }
        if (!any)
            continue;
        if (*o)
            strcat(o, "\n\n");
        strcat(o, s[i].head);
        if (whole) {
            strcat(o, "\n");
            strcat(o, s[i].body);
            continue;
        }
        int line = 0;                       /* the heading, then the picked lines */
        for (const char *l = s[i].body; *l; line++) {
            const char *e = strchr(l, '\n');
            size_t n = e ? (size_t) (e - l) : strlen(l);
            for (int j = 0; j < ne; j++)
                if (en[j].sec == i && en[j].line == line && want[j]) {
                    strcat(o, "\n\n");
                    strncat(o, l, n);
                }
            if (!e)
                break;
            l = e + 1;
        }
    }
    free(want);
    free(en);
    secs_free(s, ns);
    return o ? o : strdup(cast);
}

static char *style_of(const WrProject *p)
{
    char *raw = mem_read(p, "style.md"), *style = trimmed(raw, strlen(raw)), *o = NULL;
    free(raw);
    if (*style && asprintf(&o, "What the author is going for: the style, tone and readers this story is written for. "
                               "Judge and write by this, not by your own taste:\n<style>\n%s\n</style>", style) < 0)
        o = NULL;
    free(style);
    return o ? o : strdup("");
}

char *mem_for_prompt(const WrProject *p, const char *open_file, size_t room, const char *about)
{
    char *style = style_of(p);
    char *raw = mem_read(p, "plans.md"), *plans = trimmed(raw, strlen(raw));
    free(raw);
    raw = mem_read(p, "cast.md");
    char *cast = trimmed(raw, strlen(raw));
    free(raw);
    if (*cast && open_file && *open_file) {     /* the people named in the chapter and the question */
        char *chapter = wr_chapter(p, open_file), *both = NULL;
        if (asprintf(&both, "%s\n%s", chapter ? chapter : "", about ? about : "") < 0)
            both = NULL;
        char *c = cast_for(cast, both ? both : "");
        free(cast);
        cast = c;
        free(both);
        free(chapter);
    }
    raw = mem_read(p, "threads.md");
    char *threads = trimmed(raw, strlen(raw));
    free(raw);
    char *fixed = NULL;
    if (asprintf(&fixed, "%s%s%s%s%s%s%s%s%s",
                 *plans ? "<plans>\nThe author's plans (what is meant to happen; not yet in the text):\n" : "", plans,
                 *plans ? "\n</plans>" : "",
                 *cast ? (*plans ? "\n\n<cast>\n" : "<cast>\n") : "", cast, *cast ? "\n</cast>" : "",
                 *threads ? (*plans || *cast ? "\n\n<threads>\n" : "<threads>\n") : "", threads,
                 *threads ? "\n</threads>" : "") < 0)
        fixed = strdup("");
    long left = (long) room - (long) strlen(fixed) - (long) strlen(style);
    char *notes = notes_text(p, open_file, 0, NULL);
    if ((long) strlen(notes) > left) {
        free(notes);
        notes = notes_text(p, open_file, 1, NULL);
    }
    if ((long) strlen(notes) > left && left > 0) {     /* the chapters around the open one */
        int n = 1;
        for (const char *s = notes; (s = strstr(s, "\n\n## ")); s += 5)
            n++;
        char **parts = calloc((size_t) n, sizeof *parts);
        int k = 0;
        for (char *s = notes; parts;) {
            char *e = strstr(s, "\n\n## ");
            parts[k++] = s;
            if (!e)
                break;
            *e = 0;
            s = e + 5;
        }
        int here = k - 1;
        for (int i = 0; i < k; i++) {
            const char *nl = strchr(parts[i], '\n');
            size_t hl = nl ? (size_t) (nl - parts[i]) : strlen(parts[i]);
            char *h = strndup(parts[i], hl);
            if (h && strstr(h, "(the chapter open now)"))
                here = i;
            free(h);
        }
        int *keep = calloc((size_t) k, sizeof *keep);
        long size = (long) strlen(parts[here]);
        if (keep)
            keep[here] = 1;
        for (int lo = here - 1, hi = here + 1; keep && (lo >= 0 || hi < k); lo--, hi++) {
            int ii[2] = { lo, hi };
            for (int q = 0; q < 2; q++)
                if (ii[q] >= 0 && ii[q] < k && size + (long) strlen(parts[ii[q]]) < left) {
                    keep[ii[q]] = 1;
                    size += (long) strlen(parts[ii[q]]);
                }
        }
        size_t cap = 1;
        for (int i = 0; i < k; i++)
            cap += strlen(parts[i]) + 5;
        char *o = calloc(1, cap);
        for (int i = 0; o && keep && i < k; i++)
            if (keep[i]) {
                if (*o)
                    strcat(o, "\n\n## ");
                strcat(o, parts[i]);
            }
        free(keep);
        free(parts);
        free(notes);
        notes = o ? o : strdup("");
    }
    char *nt = trimmed(notes, strlen(notes));
    char *out = NULL;
    if (!*fixed && !*nt) {
        out = style;
        style = NULL;
    } else {
        char *body = NULL;
        if (asprintf(&body, "%s%s%s%s", fixed, *nt && left > 0 ? (*fixed ? "\n\n<chapter_notes>\n" : "<chapter_notes>\n") : "",
                     *nt && left > 0 ? notes : "", *nt && left > 0 ? "\n</chapter_notes>" : "") < 0)
            body = strdup("");
        if (asprintf(&out, "%s%sThe story bible (what the archivist recorded about the whole story, and the author's "
                           "plans):\n<bible>\n%s\n</bible>", *style ? style : "", *style ? "\n\n" : "", body) < 0)
            out = strdup("");
        free(body);
    }
    free(nt);
    free(notes);
    free(fixed);
    free(threads);
    free(cast);
    free(plans);
    free(style);
    return out ? out : strdup("");
}

/* ---- reading (AIcove's Remember): one request at a time, each answer taking it on ---- */
enum { STEP_NOTE, STEP_CAST, STEP_THREADS, STEP_PAGE };
static struct {
    int on, stopping;
    SxApp *app;
    WrProject p;                        /* the story (its id, title, chapters) */
    char **files;
    int n, i, pages, again, done_count, made;
    MemCalls calls;
    size_t room;
    Stream *stream;
    char *got;                          /* the answer coming */
    int step;
    /* the note in reading: its pieces, the notes of the pieces, its number and title */
    char **pieces;
    int npieces, ipiece;
    char **piece_notes;
    char *intro, *note, title[300], chapter_hash[17];
    int num;
    /* making a page again: its batches */
    int page_k, nbatch, ibatch;
    char **batches;
    char *page;
} R;

static void next_file(void);
static void ask(const char *task, int step);

static void finish(const char *error)
{
    if (R.stream)
        stream_stop(R.stream);
    R.stream = NULL;
    for (int i = 0; i < R.n; i++)
        free(R.files[i]);
    free(R.files);
    for (int i = 0; i < R.npieces; i++) {
        free(R.pieces[i]);
        free(R.piece_notes ? R.piece_notes[i] : NULL);
    }
    free(R.pieces);
    free(R.piece_notes);
    for (int i = 0; i < R.nbatch; i++)
        free(R.batches[i]);
    free(R.batches);
    free(R.intro);
    free(R.note);
    free(R.got);
    free(R.page);
    MemCalls c = R.calls;
    wr_free(&R.p);
    memset(&R, 0, sizeof R);
    if (c.done)
        c.done(error, c.data);
}

static void say(const char *t)
{
    if (R.calls.progress)
        R.calls.progress(t, R.calls.data);
}

static void got_piece(const char *text, void *data)
{
    (void) data;
    size_t a = R.got ? strlen(R.got) : 0, b = strlen(text);
    char *m = realloc(R.got, a + b + 1);
    if (m) {
        memcpy(m + a, text, b + 1);
        R.got = m;
    }
}

/* the answer without a code fence around it */
static char *answer(void)
{
    char *t = R.got ? R.got : strdup("");
    R.got = NULL;
    sx_trim(t);
    if (!strncmp(t, "```", 3)) {
        char *nl = strchr(t, '\n');
        if (nl)
            memmove(t, nl + 1, strlen(nl + 1) + 1);
    }
    size_t l = strlen(t);
    if (l >= 4 && !strcmp(t + l - 4, "\n```"))
        t[l - 4] = 0;
    sx_trim(t);
    return t;
}

static void next_page_batch(void);

static void pages_after_note(void)      /* the cast, then the threads, brought up to date */
{
    char *cast = mem_read(&R.p, "cast.md"), *ct = trimmed(cast, strlen(cast)), *task = NULL, line[400];
    free(cast);
    snprintf(line, sizeof line, _("Chapter %d: updating the cast…"), R.num);
    say(line);
    if (asprintf(&task, "%s\n\nThe cast list so far:\n<cast>\n%s\n</cast>\n\nThe entry for chapter %d (%s):\n<entry>\n%s\n</entry>",
                 CAST_UPDATE, *ct ? ct : "(empty)", R.num, R.title, R.note) < 0)
        task = NULL;
    free(ct);
    ask(task ? task : "", STEP_CAST);
    free(task);
}

static void step_done(const char *error, void *data)
{
    (void) data;
    R.stream = NULL;
    if (!R.on)
        return;
    if (error && *error) {
        finish(error);
        return;
    }
    if (R.stopping) {
        finish(NULL);
        return;
    }
    char *got = answer();
    SxJson *index = read_index(&R.p);
    if (R.step == STEP_NOTE) {
        R.piece_notes[R.ipiece++] = got;
        got = NULL;
        if (R.ipiece < R.npieces) {         /* the next piece of a long chapter */
            char *task = NULL, which[64];
            snprintf(which, sizeof which, " (part %d of %d)", R.ipiece + 1, R.npieces);
            if (asprintf(&task, "%s\nChapter %d: %s%s\n<chapter>\n%s\n</chapter>\n\n%s", R.intro, R.num, R.title, which,
                         R.pieces[R.ipiece], NOTE_TASK) < 0)
                task = NULL;
            ask(task ? task : "", STEP_NOTE);
            free(task);
            sx_json_free(index);
            return;
        }
        int any = 0;
        for (int k = 0; k < R.npieces; k++)
            any |= R.piece_notes[k] && *R.piece_notes[k];
        if (!any) {
            sx_json_free(index);
            R.i++;
            next_file();
            return;
        }
        free(R.note);
        if (R.npieces == 1) {
            R.note = strdup(R.piece_notes[0]);
        } else {
            size_t cap = 1;
            for (int k = 0; k < R.npieces; k++)
                cap += strlen(R.piece_notes[k]) + 32;
            R.note = calloc(1, cap);
            for (int k = 0; R.note && k < R.npieces; k++) {
                char head[32];
                snprintf(head, sizeof head, "%s#### Part %d\n\n", k ? "\n\n" : "", k + 1);
                strcat(R.note, head);
                strcat(R.note, R.piece_notes[k]);
            }
        }
        const char *file = R.files[R.i];
        char name[64], mname[80], path[1300];
        snprintf(name, sizeof name, "chapters/%s", file);
        snprintf(mname, sizeof mname, ".model/chapters/%s", file);
        bible_path(&R.p, name, path, sizeof path);
        write_page(path, R.note ? R.note : "");
        bible_path(&R.p, mname, path, sizeof path);
        write_page(path, R.note ? R.note : "");
        SxJson *e = sx_json_new_object();
        sx_json_set(e, "hash", sx_json_new_string(R.chapter_hash));
        sx_json_set(e, "locked", sx_json_new_bool(0));
        sx_json_set(e, "time", sx_json_new_double((double) time(NULL)));
        sx_json_set(sx_json_get(index, "notes"), file, e);
        write_index(&R.p, index);
        R.made++;
        if (R.calls.noted)
            R.calls.noted(file, R.calls.data);
        sx_json_free(index);
        if (R.pages == 1) {
            pages_after_note();
            return;
        }
        R.i++;
        next_file();
        return;
    }
    if (R.step == STEP_CAST) {
        if (*got) {
            char *cast = mem_read(&R.p, "cast.md"), *mc = mem_read(&R.p, ".model/cast.md"), path[1300];
            char *merged = merge_sections(cast, got, sx_json_get(sx_json_get(index, "locked"), "cast.md"));
            SxJson *none = sx_json_new_array();
            char *mm = merge_sections(mc, got, none);
            sx_json_free(none);
            bible_path(&R.p, "cast.md", path, sizeof path);
            write_page(path, merged);
            bible_path(&R.p, ".model/cast.md", path, sizeof path);
            write_page(path, mm);
            free(cast);
            free(mc);
            free(merged);
            free(mm);
        }
        free(got);
        sx_json_free(index);
        char *th = mem_read(&R.p, "threads.md"), *tt = trimmed(th, strlen(th)), *task = NULL, line[400];
        free(th);
        snprintf(line, sizeof line, _("Chapter %d: updating the threads…"), R.num);
        say(line);
        if (asprintf(&task, "%s\n\nThe threads so far:\n<threads>\n%s\n</threads>\n\nThe entry for chapter %d (%s):\n<entry>\n%s\n</entry>",
                     THREADS_UPDATE, *tt ? tt : "(none yet)", R.num, R.title, R.note) < 0)
            task = NULL;
        free(tt);
        ask(task ? task : "", STEP_THREADS);
        free(task);
        return;
    }
    if (R.step == STEP_THREADS) {
        if (*got && strstr(got, "## ")) {
            char path[1300];
            bible_path(&R.p, ".model/threads.md", path, sizeof path);
            write_page(path, got);
            char *merged = merge_locked(&R.p, "threads.md", got, index);
            bible_path(&R.p, "threads.md", path, sizeof path);
            write_page(path, merged);
            free(merged);
        }
        free(got);
        sx_json_free(index);
        R.i++;
        next_file();
        return;
    }
    if (R.step == STEP_PAGE) {
        if (*got) {
            free(R.page);
            R.page = got;
            got = NULL;
        }
        free(got);
        sx_json_free(index);
        R.ibatch++;
        next_page_batch();
        return;
    }
    free(got);
    sx_json_free(index);
}

static void ask(const char *task, int step)
{
    R.step = step;
    free(R.got);
    R.got = NULL;
    SxJson *req = sx_json_new_object(), *msgs = sx_json_new_array(), *s = sx_json_new_object(), *u = sx_json_new_object();
    sx_json_set(s, "role", sx_json_new_string("system"));
    sx_json_set(s, "content", sx_json_new_string(ARCHIVIST));
    sx_json_set(u, "role", sx_json_new_string("user"));
    sx_json_set(u, "content", sx_json_new_string(task));
    sx_json_push(msgs, s);
    sx_json_push(msgs, u);
    sx_json_set(req, "messages", msgs);
    sx_json_set(req, "stream", sx_json_new_bool(1));
    app_style(req, 1);                  /* Factual, thinking off: as AIcove's archivist */
    SxJson *kw = sx_json_new_object();
    sx_json_set(kw, "enable_thinking", sx_json_new_bool(0));
    sx_json_set(req, "chat_template_kwargs", kw);
    char *body = sx_json_write(req, 0);
    sx_json_free(req);
    static const StreamCalls CALLS = { .piece = got_piece, .done = step_done };
    R.stream = body ? stream_start(R.app, body, &CALLS) : NULL;
    free(body);
    if (!R.stream)
        finish(_("the model couldn't be asked"));
}

/* the chapter's body in pieces that fit the model (at paragraph ends) */
static int split_body(const char *body, char ***out)
{
    size_t size = R.room > 7000 ? R.room - 3000 : 4000;
    int n = 0, cap = 4;
    char **v = malloc(sizeof *v * (size_t) cap);
    char *cur = NULL;
    for (const char *l = body; v;) {
        const char *e = strchr(l, '\n');
        size_t k = e ? (size_t) (e - l) : strlen(l);
        if (cur && strlen(cur) + k > size) {
            if (n == cap) {
                char **t = realloc(v, sizeof *t * (size_t) (cap *= 2));
                if (!t)
                    break;
                v = t;
            }
            v[n++] = cur;
            cur = NULL;
        }
        char *nc = NULL;
        if (asprintf(&nc, "%s%s%.*s", cur ? cur : "", cur ? "\n" : "", (int) k, l) >= 0) {
            free(cur);
            cur = nc;
        }
        if (!e)
            break;
        l = e + 1;
    }
    if (cur && v) {
        if (n == cap) {
            char **t = realloc(v, sizeof *t * (size_t) (cap + 1));
            if (t)
                v = t;
        }
        v[n++] = cur;
    }
    *out = v;
    return n;
}

static void make_pages(void);

static void next_file(void)
{
    for (int k = 0; k < R.npieces; k++) {
        free(R.pieces[k]);
        free(R.piece_notes ? R.piece_notes[k] : NULL);
    }
    free(R.pieces);
    free(R.piece_notes);
    R.pieces = R.piece_notes = NULL;
    R.npieces = R.ipiece = 0;
    if (R.stopping) {
        finish(NULL);
        return;
    }
    for (; R.i < R.n; R.i++) {
        const char *file = R.files[R.i];
        char *text = wr_chapter(&R.p, file);
        SxJson *index = read_index(&R.p);
        int st = note_state_in(&R.p, index, file, text);
        sx_json_free(index);
        const char *body0 = wr_body_of(text ? text : "");
        if (st == MEM_LOCKED || (st == MEM_OK && !R.again) || !wr_words(body0)) {
            free(text);
            continue;
        }
        int num = 1;
        for (int k = 0; k < R.p.n; k++)
            if (!strcmp(R.p.ch[k].file, file))
                num = k + 1;
        R.num = num;
        char fb[32];
        snprintf(fb, sizeof fb, "Chapter %d", num);
        wr_title_of(text, fb, R.title, sizeof R.title);
        chapter_hash(text, R.chapter_hash);
        R.done_count++;
        char line[500];
        snprintf(line, sizeof line, _("Reading chapter %d (%d of %d to read): %s…"), num, R.done_count, R.n, R.title);
        say(line);
        /* what it's told first: the story's title, the people known, the story so far */
        char *cast = mem_read(&R.p, "cast.md"), names[3000] = "";
        Sec *s;
        int ns = sections(cast, &s);
        for (int k = 0; k < ns; k++)
            if (*s[k].head) {
                size_t l = strlen(names);
                snprintf(names + l, sizeof names - l, "%s%s", l ? ", " : "", s[k].head + 3);
            }
        secs_free(s, ns);
        free(cast);
        char *before = notes_text(&R.p, NULL, 1, file);
        if (strlen(before) > R.room / 3) {
            const char *tail = before + strlen(before) - R.room / 3;
            while (((unsigned char) *tail & 0xc0) == 0x80)
                tail++;
            char *b2 = NULL;
            if (asprintf(&b2, "[…]\n%s", tail) >= 0) {
                free(before);
                before = b2;
            }
        }
        free(R.intro);
        if (asprintf(&R.intro, "The novel is \"%s\".\n%s%s%s%s%s%s", R.p.title, *names ? "Characters known so far (use these names): " : "",
                     names, *names ? ".\n" : "", *before ? "The story so far, chapter by chapter:\n<so_far>\n" : "", before,
                     *before ? "\n</so_far>\n" : "") < 0)
            R.intro = strdup("");
        free(before);
        char *body = trimmed(body0, strlen(body0));
        free(text);
        if (strlen(body) + 2000 < R.room) {
            R.pieces = malloc(sizeof *R.pieces);
            if (R.pieces) {
                R.pieces[0] = body;
                R.npieces = 1;
            }
        } else {
            R.npieces = split_body(body, &R.pieces);
            free(body);
        }
        R.piece_notes = calloc((size_t) (R.npieces ? R.npieces : 1), sizeof *R.piece_notes);
        char *task = NULL, which[64] = "";
        if (R.npieces > 1)
            snprintf(which, sizeof which, " (part 1 of %d)", R.npieces);
        if (asprintf(&task, "%s\nChapter %d: %s%s\n<chapter>\n%s\n</chapter>\n\n%s", R.intro, num, R.title, which,
                     R.npieces ? R.pieces[0] : "", NOTE_TASK) < 0)
            task = NULL;
        ask(task ? task : "", STEP_NOTE);
        free(task);
        return;
    }
    if (R.pages == 2) {
        make_pages();
        return;
    }
    finish(NULL);
}

/* the cast and the threads made again from all notes, in batches that fit */
static void make_pages(void)
{
    R.page_k = 0;
    R.ibatch = 0;
    free(R.page);
    R.page = NULL;
    for (int i = 0; i < R.nbatch; i++)
        free(R.batches[i]);
    free(R.batches);
    R.batches = NULL;
    R.nbatch = 0;
    char *all = notes_text(&R.p, NULL, 0, NULL);
    if (!*all) {
        free(all);
        finish(NULL);
        return;
    }
    /* the entries: split at "\n\n## " */
    int n = 0, cap = 8;
    char **en = malloc(sizeof *en * (size_t) cap);
    for (char *s = all; en;) {
        char *e = strstr(s, "\n\n## ");
        size_t k = e ? (size_t) (e - s) : strlen(s);
        char *one = NULL;
        if (asprintf(&one, "%s%.*s", n && strncmp(s, "## ", 3) ? "## " : "", (int) k, s) >= 0) {
            if (n == cap) {
                char **t = realloc(en, sizeof *t * (size_t) (cap *= 2));
                if (!t)
                    break;
                en = t;
            }
            en[n++] = one;
        }
        if (!e)
            break;
        s = e + 2;
    }
    free(all);
    R.batches = calloc((size_t) (n + 1), sizeof *R.batches);
    size_t size = 0;
    char *batch = NULL;
    for (int i = 0; en && R.batches && i < n; i++) {
        if (batch && size + strlen(en[i]) > R.room / 2) {
            R.batches[R.nbatch++] = batch;
            batch = NULL;
            size = 0;
        }
        char *nb = NULL;
        if (asprintf(&nb, "%s%s%s", batch ? batch : "", batch ? "\n\n" : "", en[i]) >= 0) {
            free(batch);
            batch = nb;
            size += strlen(en[i]);
        }
        free(en[i]);
    }
    if (batch && R.batches)
        R.batches[R.nbatch++] = batch;
    free(en);
    next_page_batch();
}

static void next_page_batch(void)
{
    static const char *const NAMES[2] = { "cast.md", "threads.md" }, *const WHAT[2] = { "cast list", "threads" };
    const char *TASKS[2] = { CAST_TASK, THREADS_TASK };
    if (R.stopping) {
        finish(NULL);
        return;
    }
    if (R.ibatch >= R.nbatch) {             /* this page made: kept, then the next */
        if (R.page) {
            SxJson *index = read_index(&R.p);
            char path[1300], mname[64];
            snprintf(mname, sizeof mname, ".model/%s", NAMES[R.page_k]);
            bible_path(&R.p, mname, path, sizeof path);
            write_page(path, R.page);
            char *merged = merge_locked(&R.p, NAMES[R.page_k], R.page, index);
            bible_path(&R.p, NAMES[R.page_k], path, sizeof path);
            write_page(path, merged);
            free(merged);
            sx_json_free(index);
        }
        free(R.page);
        R.page = NULL;
        R.ibatch = 0;
        if (++R.page_k >= 2) {
            finish(NULL);
            return;
        }
    }
    char line[200];
    if (R.nbatch > 1)
        snprintf(line, sizeof line, _("Writing the %s (%d of %d)…"), WHAT[R.page_k], R.ibatch + 1, R.nbatch);
    else
        snprintf(line, sizeof line, _("Writing the %s…"), WHAT[R.page_k]);
    say(line);
    char *task = NULL;
    if (R.page) {
        if (asprintf(&task, "%s\n\nThe %s so far:\n<so_far>\n%s\n</so_far>\n\nMore chapter entries; write the complete "
                            "updated %s:\n<entries>\n%s\n</entries>", TASKS[R.page_k], WHAT[R.page_k], R.page, WHAT[R.page_k],
                     R.batches[R.ibatch]) < 0)
            task = NULL;
    } else if (asprintf(&task, "%s\n\n<entries>\n%s\n</entries>", TASKS[R.page_k], R.batches[R.ibatch]) < 0) {
        task = NULL;
    }
    ask(task ? task : "", STEP_PAGE);
    free(task);
}

int mem_build(SxApp *app, const WrProject *p, char *const *files, int n, int pages, int again, const MemCalls *calls)
{
    if (R.on)
        return -1;
    memset(&R, 0, sizeof R);
    if (wr_read(p->id, &R.p))
        return -1;
    R.on = 1;
    R.app = app;
    R.calls = *calls;
    R.pages = pages;
    R.again = again;
    R.files = calloc((size_t) (n ? n : 1), sizeof *R.files);
    for (int i = 0; R.files && i < n; i++)
        R.files[R.n++] = strdup(files[i]);
    int ctx = app_n_ctx() > 0 ? app_n_ctx() : 8192;
    R.room = (size_t) (ctx * 0.7 * 3.2);
    next_file();
    return 0;
}

void mem_stop(void)
{
    if (!R.on)
        return;
    R.stopping = 1;
    if (R.stream)
        stream_stop(R.stream);
}

int mem_busy(void)
{
    return R.on;
}
