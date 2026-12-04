/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Never write: words no persona may use (~/AIcove/never.txt, one a line; made with "something" the
 * first time). Blocked hard: each of a word's forms ("w", " w", "W", " W") that is one token of the
 * model that runs goes into the request's logit_bias as false (never). A form of several tokens can't
 * be blocked without blocking its pieces everywhere ("a" in "a testament"): it's left out, and the
 * window says which words that are. What the model's tokens are is asked once (/tokenize, one call
 * for all words) and kept until the model or the list changes. */
#define _GNU_SOURCE
#include "never.h"
#include "stream.h"
#include "../settings/sys.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void path_of(char *out, size_t n)
{
    const char *home = getenv("HOME");
    snprintf(out, n, "%s/AIcove/never.txt", home ? home : "");
}

/* the list as it is in the file (made the first time), malloc'd */
static char *list_text(void)
{
    char path[1100];
    path_of(path, sizeof path);
    FILE *f = fopen(path, "re");
    if (!f) {
        if (sx_mkdirs_for(path, 0755) == 0 && (f = fopen(path, "wx"))) {
            fputs("something\n", f);
            fclose(f);
        }
        return strdup("something\n");
    }
    char *s = NULL;
    size_t cap = 0, len = 0;
    char buf[4096];
    size_t k;
    while ((k = fread(buf, 1, sizeof buf, f)) > 0) {
        if (len + k + 1 > cap) {
            char *t = realloc(s, cap = (len + k + 1) * 2);
            if (!t)
                break;
            s = t;
        }
        memcpy(s + len, buf, k);
        len += k;
    }
    fclose(f);
    if (!s)
        return strdup("");
    s[len] = 0;
    return s;
}

static long list_changed_at(void)
{
    char path[1100];
    struct stat st;
    path_of(path, sizeof path);
    return stat(path, &st) ? 0 : (long) st.st_mtim.tv_sec * 1000 + st.st_mtim.tv_nsec / 1000000;
}

/* ---- what this model can block ---- */
static struct {
    char model[300];
    long at;                        /* the list's change time it was worked out for */
    int done;
    int *ids, n;
    char *cannot;                   /* the words it can't block, ", " between ("" none) */
    int asked;                      /* the model answered (0: no model, or it can't say) */
} C;

/* a word's four forms: as it is and capitalised, each also after a space */
static void forms(const char *w, char out[4][200])
{
    snprintf(out[0], 200, "%s", w);
    snprintf(out[1], 200, " %s", w);
    snprintf(out[2], 200, "%s", w);
    out[2][0] = (char) toupper((unsigned char) out[2][0]);
    snprintf(out[3], 200, " %s", w);
    out[3][1] = (char) toupper((unsigned char) out[3][1]);
}

static void work_out(const char *model)
{
    long at = list_changed_at();
    if (C.done && C.at == at && !strcmp(C.model, model ? model : ""))
        return;
    free(C.ids);
    free(C.cannot);
    memset(&C, 0, sizeof C);
    snprintf(C.model, sizeof C.model, "%s", model ? model : "");
    C.at = at;
    C.done = 1;
    char *text = list_text();
    char *words[256];
    int nw = 0;
    for (char *save = NULL, *l = strtok_r(text, "\n", &save); l && nw < 256; l = strtok_r(NULL, "\n", &save)) {
        sx_trim(l);
        if (*l && *l != '#' && strlen(l) < 190)
            words[nw++] = l;
    }
    if (!nw || !model || !*model) {
        C.cannot = strdup("");
        free(text);
        return;
    }
    /* all words in one text: "w w" and "W W" a line each, so each form stands on its own */
    size_t cap = 1;
    for (int i = 0; i < nw; i++)
        cap += 4 * strlen(words[i]) + 8;
    char *content = calloc(1, cap);
    for (int i = 0; content && i < nw; i++) {
        char f[4][200];
        forms(words[i], f);
        strcat(content, f[0]);
        strcat(content, f[1]);
        strcat(content, "\n");
        strcat(content, f[2]);
        strcat(content, f[3]);
        strcat(content, "\n");
    }
    SxJson *req = sx_json_new_object();
    sx_json_set(req, "content", sx_json_new_string(content ? content : ""));
    sx_json_set(req, "with_pieces", sx_json_new_bool(1));
    char *body = sx_json_write(req, 0);
    sx_json_free(req);
    free(content);
    char *argv[] = { "curl", "-s", "--max-time", "5", "-H", "Content-Type: application/json", "--data-binary", "@-",
                     (char *) ai_url("/tokenize"), NULL };
    char *out = NULL;
    int code = body ? sx_run(argv, body, NULL, SX_RUN_QUIET, &out) : -1;
    free(body);
    SxJson *res = code == 0 && out ? sx_json_parse(out, (size_t) -1, NULL) : NULL;
    free(out);
    SxJson *toks = sx_json_get(res, "tokens");
    int blocked[256] = { 0 };
    size_t nt = sx_json_len(toks);
    C.ids = calloc(nt ? nt : 1, sizeof *C.ids);
    for (size_t t = 0; C.ids && t < nt; t++) {
        SxJson *tok = sx_json_at(toks, t);
        const char *piece = sx_json_str(sx_json_get(tok, "piece"));
        if (!piece)
            continue;
        C.asked = 1;
        for (int i = 0; i < nw; i++) {
            char f[4][200];
            forms(words[i], f);
            for (int k = 0; k < 4; k++)
                if (!strcmp(piece, f[k])) {
                    int id = (int) sx_json_int(sx_json_get(tok, "id"), -1), seen = 0;
                    for (int j = 0; j < C.n; j++)
                        seen |= C.ids[j] == id;
                    if (id >= 0 && !seen)
                        C.ids[C.n++] = id;
                    blocked[i] = 1;
                }
        }
    }
    sx_json_free(res);
    size_t clen = 1;
    for (int i = 0; i < nw; i++)
        clen += strlen(words[i]) + 2;
    C.cannot = calloc(1, clen);
    for (int i = 0; C.cannot && C.asked && i < nw; i++)
        if (!blocked[i]) {
            if (*C.cannot)
                strcat(C.cannot, ", ");
            strcat(C.cannot, words[i]);
        }
    free(text);
}

void never_to(SxJson *req, const char *model)
{
    never_model(model);
    work_out(model);
    if (!C.n)
        return;
    SxJson *bias = sx_json_new_array();
    for (int i = 0; i < C.n; i++) {
        SxJson *pair = sx_json_new_array();
        sx_json_push(pair, sx_json_new_int(C.ids[i]));
        sx_json_push(pair, sx_json_new_bool(0));     /* false: never */
        sx_json_push(bias, pair);
    }
    sx_json_set(req, "logit_bias", bias);
}

/* ---- its page in Settings ---- */
static char RUN[300];               /* the model running when Settings was opened, or used last */

void never_model(const char *model)
{
    snprintf(RUN, sizeof RUN, "%s", model ? model : "");
}

static struct {
    SysForm *f;
    SxWidget *box, *note;
} W;

static void say_what_cannot(void)
{
    char t[2400];
    work_out(RUN);
    if (!*RUN)
        snprintf(t, sizeof t, "%s", _("No model runs: which words it can block shows once one does."));
    else if (!C.asked)
        snprintf(t, sizeof t, "%s", _("The model didn't say what its words are: nothing is blocked."));
    else if (*C.cannot)
        snprintf(t, sizeof t, _("Several pieces for this model, so not blocked: %.2000s"), C.cannot);
    else
        snprintf(t, sizeof t, "%s", _("This model blocks them all."));
    sx_para_set(W.note, t);
}

static void on_edit(SxWidget *w, void *data)
{
    (void) w;
    (void) data;
    form_changed(W.f);
}

static void build(SysForm *f)
{
    W.f = f;
    form_full_width(f);
    SxWindow *win = form_window(f);
    form_text(f, N_("Words no persona may use, one a line. The model has to choose another word. Phrases of several "
                    "words can't be blocked."));
    W.box = sx_textbox_new(win, "", 8);
    sx_widget_on_change(W.box, on_edit, NULL);
    form_grow(f, W.box, 220);
    W.note = sx_para_new(win, "", SX_LABEL_DIM);
    form_wide(f, W.note);
}

static void load(SysForm *f)
{
    (void) f;
    char *text = list_text();
    sx_textbox_set(W.box, text);
    free(text);
    say_what_cannot();
}

static int apply(SysForm *f, char *msg, int len)
{
    (void) f;
    char path[1100], tmp[1200];
    path_of(path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    const char *t = sx_textbox_get(W.box);
    FILE *fp = fopen(tmp, "we");
    int ok = fp && fputs(t, fp) >= 0 && (!*t || t[strlen(t) - 1] == '\n' || fputc('\n', fp) != EOF);
    if (fp && fclose(fp))
        ok = 0;
    if (!ok || rename(tmp, path)) {
        unlink(tmp);
        snprintf(msg, (size_t) len, "%s", _("Couldn't save it."));
        return 0;
    }
    say_what_cannot();
    snprintf(msg, (size_t) len, "%s", _("Saved. It counts from the next message on."));
    return 1;
}

const SysPage page_never = {
    .area = N_("AI"), .name = N_("Never write"), .id = "ai/never",
    .words = "never write words block ban forbidden",
    .about = "Words no persona may use.",
    .build = build, .load = load, .apply = apply,
};
