/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The talk, as AIcove's Writing tab has it (gui_writing.py, TalkPanel): on the right of the
 * Writing window a persona reads the open chapter and talks with you about it, or about the
 * selected passage. One talk per chapter, in AIcove's format:
 *   writing/<id>/talk/c001.json   {"messages": [{role, content, shown, time, target, style} …]}
 * The system prompt: the persona's prompt and memories, AIcove's RULES, then the story and the
 * chapter as it stands (a long one cut around where you are). The last messages that fit go with
 * it, the last one with AIcove's REMINDER. No model running: the persona's own is started first.
 * Rewrites (<rewrite> blocks) show in the talk as they are for now; turning them into changes in
 * the text comes with the suggestions (stage 2, step 3). */
#define _GNU_SOURCE
#include "talk.h"
#include "app.h"
#include "chat.h"
#include "memory.h"
#include "stream.h"
#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <ctype.h>
#include <dirent.h>
#include <stdint.h>
#include <strings.h>

#include "talk_texts.h"

static struct {
    SxApp *app;
    SxWindow *win;
    TalkHost h;
    SxWidget *persona, *state, *view, *target, *input, *grip, *fresh, *think, *send, *stop;
    SxWidget *tmpl, *run, *tdir;        /* the templates (writing/templates), Run, their folder */
    struct Tmpl { char name[128], on[16], style[32]; char *prompt; } *tm;
    int ntm;
    /* a passage template going over the text: its passages, one request each */
    size_t *pass_at, *pass_len;
    int npass, ipass, pass_added, pass_tmpl, pass_stop;
    char *pass_text, pass_file[16];
    int input_h;                        /* the box's height as you dragged it (px at scale 1; 0: 84) */
    Persona *ps;                        /* the personas, for the dropdown */
    int np;
    int shown;
    SxJson *talk;                       /* the messages (an array) */
    char talk_file[1300];               /* where they are ("" no chapter) */
    Stream *stream;
    char *live;                         /* the answer as it comes */
    int live_i;                         /* its place in the view */
    int reload_later;                   /* the chapter changed while an answer came */
    unsigned waiting, ticker;           /* waiting for a model to start; the target line */
    int waited;
} T;

/* ---- what's kept: ~/.local/state/aicove/writing ("panel: on", "think: off", "persona: id") ---- */
static void state_path(char *out, size_t n)
{
    const char *home = getenv("HOME");
    snprintf(out, n, "%s/.local/state/aicove/writing", home ? home : "");
}

static void state_get(const char *key, char *out, size_t n)
{
    char path[1100], line[400];
    *out = 0;
    state_path(path, sizeof path);
    FILE *f = fopen(path, "re");
    size_t k = strlen(key);
    while (f && fgets(line, sizeof line, f))
        if (!strncmp(line, key, k) && line[k] == ':') {
            snprintf(out, n, "%s", line + k + 1);
            sx_trim(out);
        }
    if (f)
        fclose(f);
}

static void state_put(const char *key, const char *value)
{
    static const char *const KEYS[] = { "panel", "think", "persona", "input" };
    char vals[4][300], path[1100], tmp[1200];
    for (int i = 0; i < 4; i++) {
        if (!strcmp(KEYS[i], key))
            snprintf(vals[i], sizeof vals[i], "%s", value);
        else
            state_get(KEYS[i], vals[i], sizeof vals[i]);
    }
    state_path(path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    if (sx_mkdirs_for(path, 0755))
        return;
    FILE *f = fopen(tmp, "we");
    if (!f)
        return;
    for (int i = 0; i < 4; i++)
        if (*vals[i])
            fprintf(f, "%s: %s\n", KEYS[i], vals[i]);
    if (fclose(f) || rename(tmp, path))
        unlink(tmp);
}

/* ---- the persona ---- */
static const Persona *persona(void)
{
    int i = sx_dropdown_get(T.persona);
    return i >= 0 && i < T.np ? &T.ps[i] : NULL;
}

static void persona_changed(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    const Persona *p = persona();
    WrProject *pr = T.h.project();
    if (!p)
        return;
    state_put("persona", p->id);
    if (pr && strcmp(pr->persona, p->id)) {     /* the story keeps who it talks with */
        snprintf(pr->persona, sizeof pr->persona, "%s", p->id);
        wr_write(pr);
    }
}

void talk_project_changed(void)
{
    WrProject *pr = T.h.project();
    char want[300] = "";
    if (pr && *pr->persona)
        snprintf(want, sizeof want, "%s", pr->persona);
    else
        state_get("persona", want, sizeof want);
    int pick = 0;
    for (int i = 0; i < T.np; i++)
        if (!strcmp(T.ps[i].id, want))
            pick = i;
    sx_dropdown_set(T.persona, T.np ? pick : -1);
}

/* ---- the talk on screen and on the disk ---- */
static const char *msg_str(SxJson *m, const char *key)
{
    return sx_json_str_or(sx_json_get(m, key), "");
}

static void paint_talk(void)
{
    chat_clear(T.view);
    for (size_t i = 0; T.talk && i < sx_json_len(T.talk); i++) {
        SxJson *m = sx_json_at(T.talk, i);
        const char *shown = msg_str(m, "shown");
        if (!*shown)
            shown = msg_str(m, "content");
        chat_add(T.view, strcmp(msg_str(m, "role"), "user") ? CHAT_MODEL : CHAT_YOU, shown);
    }
    chat_to_end(T.view);
}

static void save_talk(void)
{
    if (!*T.talk_file || !T.talk)
        return;
    char tmp[1400];
    snprintf(tmp, sizeof tmp, "%s.tmp", T.talk_file);
    if (sx_mkdirs_for(T.talk_file, 0755))
        return;
    SxJson *all = sx_json_new_object();
    char *t = sx_json_write(T.talk, 0);
    sx_json_set(all, "messages", t ? sx_json_parse(t, (size_t) -1, NULL) : sx_json_new_array());
    free(t);
    if (sx_json_write_file(tmp, all, 1) == 0)
        rename(tmp, T.talk_file);
    else
        unlink(tmp);
    sx_json_free(all);
}

/* the first prompt: writing/first-prompt.txt (made with AIcove's FIRST; empty: none) */
static char *first_prompt(void)
{
    char dir[1100], path[1200];
    wr_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/first-prompt.txt", dir);
    FILE *f = fopen(path, "re");
    if (!f) {
        if (sx_mkdirs_for(path, 0755) == 0 && (f = fopen(path, "we"))) {
            fputs(FIRST, f);
            fclose(f);
        }
        f = fopen(path, "re");
    }
    char *s = calloc(1, 8192);
    if (f && s) {
        size_t k = fread(s, 1, 8191, f);
        s[k] = 0;
    }
    if (f)
        fclose(f);
    if (s)
        sx_trim(s);
    return s ? s : strdup("");
}

static void load_talk(void)
{
    sx_json_free(T.talk);
    T.talk = NULL;
    *T.talk_file = 0;
    WrProject *p = T.h.project();
    const char *file = T.h.file();
    if (p && *file) {
        char dir[1100], base[16];
        wr_folder(p->id, dir, sizeof dir);
        snprintf(base, sizeof base, "%.*s", (int) (strlen(file) > 3 ? strlen(file) - 3 : 0), file);
        snprintf(T.talk_file, sizeof T.talk_file, "%s/talk/%s.json", dir, base);
        SxJson *all = sx_json_read_file(T.talk_file, NULL);
        SxJson *m = sx_json_get(all, "messages");
        char *t = m ? sx_json_write(m, 0) : NULL;
        T.talk = t ? sx_json_parse(t, (size_t) -1, NULL) : NULL;
        free(t);
        sx_json_free(all);
    }
    if (!T.talk)
        T.talk = sx_json_new_array();
    /* a chapter with text and no talk yet: the first prompt ready in the box, Enter sends it */
    char *first = first_prompt();
    const char *typed = sx_textbox_get(T.input);
    char *tt = strdup(typed ? typed : "");
    if (tt)
        sx_trim(tt);
    if (tt && (!*tt || !strcmp(tt, first))) {
        int has_text = 0;
        if (*T.talk_file && p) {
            char *text = wr_chapter(p, file);
            const char *b = wr_body_of(text ? text : "");
            while (*b == ' ' || *b == '\n' || *b == '\t')
                b++;
            has_text = *b != 0;
            free(text);
        }
        sx_textbox_set(T.input, *first && !sx_json_len(T.talk) && has_text ? first : "");
    }
    free(tt);
    free(first);
    paint_talk();
}

void talk_chapter_changed(void)
{
    if (!T.win)
        return;
    if (T.stream || T.waiting) {        /* once the answer is in */
        T.reload_later = 1;
        return;
    }
    load_talk();
}

/* ---- the target: the selection, or the cursor ---- */
static void show_target(void)
{
    if (!*T.h.file()) {
        sx_label_set(T.target, "");
        return;
    }
    size_t a, b;
    if (sx_code_selection(T.h.editor, &a, &b)) {
        char *t = sx_code_get(T.h.editor), line[200];
        char *piece = t ? strndup(t + a, b - a) : NULL;
        snprintf(line, sizeof line, _("Working on the selection: %d words"), piece ? wr_words(piece) : 0);
        free(piece);
        free(t);
        sx_label_set(T.target, line);
    } else {
        sx_label_set(T.target, _("Nothing selected: questions are about the whole chapter; changes go in at the cursor"));
    }
}

static void tick(SxApp *app, void *d)
{
    (void) app;
    (void) d;
    T.ticker = 0;
    if (!T.win)
        return;
    show_target();
    const char *run = app_running();
    char line[400];
    if (T.waiting)
        snprintf(line, sizeof line, "%s", _("Starting the model…"));
    else if (*run)
        snprintf(line, sizeof line, _("Model: %s"), run);
    else
        snprintf(line, sizeof line, "%s", app_starting() ? _("Starting the model…")
                                                         : _("No model runs: the persona's own starts when you send"));
    sx_label_set(T.state, line);
    T.ticker = sx_after(T.app, 700, tick, NULL);
}

static void busy(int on)
{
    sx_widget_show(T.send, !on);
    sx_widget_show(T.stop, on);
    sx_window_relayout(T.win);
}

/* ---- asking ---- */
static int n_ctx(void)
{
    return app_n_ctx() > 0 ? app_n_ctx() : 8192;
}

/* the system prompt: the persona, AIcove's rules, the story and the chapter (at most 45 % of the
 * context, cut around where you are) */
static char *system_text(const Persona *p, size_t where)
{
    WrProject *pr = T.h.project();
    char *ft = T.h.text();
    if (!ft)
        ft = strdup("");
    size_t room = (size_t) (n_ctx() * 0.45 * 3.2), len = strlen(ft);
    char *cut = NULL;
    if (len > room) {
        size_t start = where > room / 2 ? where - room / 2 : 0;
        if (start > len - room)
            start = len - room;
        while (start > 0 && ((unsigned char) ft[start] & 0xc0) == 0x80)
            start--;
        size_t end = start + room;
        while (end < len && ((unsigned char) ft[end] & 0xc0) == 0x80)
            end++;
        if (asprintf(&cut, "%s%.*s%s", start ? "[…]\n" : "", (int) (end - start), ft + start,
                     end < len ? "\n[…]" : "") < 0)
            cut = NULL;
    }
    char title[300];
    wr_title_of(ft, "this chapter", title, sizeof title);
    char *who = app_persona_text(p), *chapter = NULL;
    if (asprintf(&chapter, "The project is \"%s\". The chapter open now is \"%s\"; this is its text as it stands:\n"
                           "<chapter>\n%s\n</chapter>", pr ? pr->title : "", title, cut ? cut : ft) < 0)
        chapter = NULL;
    /* as AIcove: the persona (prompt and memories), the rules, the story memory (at most 30 % of the
     * context; the people named in the question with it), the chapter */
    const char *about = "";
    for (size_t i = sx_json_len(T.talk); i-- > 0;)
        if (!strcmp(msg_str(sx_json_at(T.talk, i), "role"), "user")) {
            about = msg_str(sx_json_at(T.talk, i), "content");
            break;
        }
    char *bible = pr ? mem_for_prompt(pr, T.h.file(), (size_t) (n_ctx() * 0.3 * 3.2), about) : NULL;
    const char *parts[] = { who, RULES, bible, chapter };
    size_t need = 1;
    for (int i = 0; i < 4; i++)
        need += (parts[i] ? strlen(parts[i]) : 0) + 2;
    char *out = calloc(1, need);
    for (int i = 0; out && i < 4; i++)
        if (parts[i] && *parts[i]) {
            if (*out)
                strcat(out, "\n\n");
            strcat(out, parts[i]);
        }
    free(who);
    free(chapter);
    free(bible);
    free(cut);
    free(ft);
    return out;
}

static void on_piece(const char *text, void *data)
{
    (void) data;
    if (!T.win)
        return;
    size_t a = T.live ? strlen(T.live) : 0, b = strlen(text);
    char *m = realloc(T.live, a + b + 1);
    if (!m)
        return;
    memcpy(m + a, text, b + 1);
    T.live = m;
    chat_append(T.view, T.live_i, text);
}

static void on_thinking(const char *words, void *data)
{
    (void) data;
    if (T.win && words)
        chat_think_add(T.view, T.live_i, words);
}

/* a <rewrite> in the answer: into the text as changes, against the selected passage, the passage
 * it's a version of, or (nothing like it) as new text at the cursor. The answer as shown: the
 * block replaced by a note (AIcove's words) */
static char *place_rewrite(const char *answer, const char *by)
{
    char *nw = sug_rewrite_in(answer);
    if (!nw)
        return NULL;
    size_t n = sx_json_len(T.talk);
    SxJson *last = NULL;                /* the question it answers */
    for (size_t i = n; i-- > 0;)
        if (!strcmp(msg_str(sx_json_at(T.talk, i), "role"), "user")) {
            last = sx_json_at(T.talk, i);
            break;
        }
    SxJson *target = sx_json_get(last, "target");
    const char *tfile = sx_json_str_or(sx_json_get(target, "file"), "");
    if (strcmp(tfile, T.h.file())) {    /* another chapter is open now: left as it is */
        free(nw);
        return sug_without_rewrite(answer, _("(its chapter isn't open now: the new version is above in the talk)"));
    }
    Sug *items = NULL;
    int k = 0, inserted = 0;
    const char *ttext = sx_json_str(sx_json_get(target, "text"));
    if (ttext) {
        k = sug_diff(ttext, nw, (size_t) sx_json_int(sx_json_get(target, "at"), 0), by, &items);
    } else {
        char *ft = T.h.text();
        size_t s, e;
        if (ft && sug_matching(ft, nw, &s, &e)) {
            char *old = strndup(ft + s, e - s), *t = strdup(nw);
            if (t)
                sx_trim(t);
            k = sug_diff(old ? old : "", t ? t : nw, s, by, &items);
            free(old);
            free(t);
        } else if (ft) {                /* new text at the cursor, on lines of its own */
            size_t fl = strlen(ft), at = (size_t) sx_json_int(sx_json_get(target, "cursor"), (long long) fl);
            if (at > fl)
                at = fl;
            char *t = wr_lines(nw);
            if (t)
                sx_trim(t);
            items = calloc(1, sizeof *items);
            if (items && t) {
                const char *head = at == 0 || ft[at - 1] == '\n' ? "" : "\n";
                const char *tail = at >= fl || ft[at] == '\n' ? "" : "\n";
                if (asprintf(&items[0].new_, "%s%s%s", head, t, tail) < 0)
                    items[0].new_ = NULL;
                items[0].old = strdup("");
                items[0].at = at;
                snprintf(items[0].by, sizeof items[0].by, "%s", by);
                items[0].time = (double) time(NULL);
                k = items[0].new_ && items[0].old ? 1 : 0;
                inserted = 1;
            }
            free(t);
        }
        free(ft);
    }
    int added = k ? T.h.suggest(items, k) : 0;
    sug_free(items, k);
    free(nw);
    char note[600];
    snprintf(note, sizeof note, added == 1 ? _("→ %d change put into the text") : _("→ %d changes put into the text"), added);
    if (k > added) {
        size_t l = strlen(note);
        snprintf(note + l, sizeof note - l, _(" (%d couldn't be placed: the text changed meanwhile)"), k - added);
    }
    if (inserted && added) {
        size_t l = strlen(note);
        snprintf(note + l, sizeof note - l, "%s", _(". Nothing was selected, so it went in at the cursor as new text; "
                                                     "to have a passage replaced, select it first"));
    }
    return sug_without_rewrite(answer, note);
}

static void on_done(const char *error, void *data)
{
    (void) data;
    if (!T.win)                         /* the window went meanwhile */
        return;
    T.stream = NULL;
    busy(0);
    char *answer = T.live ? T.live : strdup("");
    T.live = NULL;
    /* leading empty lines away */
    char *a = answer;
    while (*a == '\n' || *a == '\r' || *a == ' ')
        a++;
    if (*a) {
        const Persona *p = persona();
        char *shown = place_rewrite(a, p ? p->name : "");
        SxJson *m = sx_json_new_object();
        sx_json_set(m, "role", sx_json_new_string("assistant"));
        sx_json_set(m, "content", sx_json_new_string(a));
        sx_json_set(m, "shown", sx_json_new_string(shown ? shown : a));
        free(shown);
        sx_json_set(m, "time", sx_json_new_double((double) time(NULL)));
        sx_json_set(m, "name", sx_json_new_string(p ? p->name : ""));
        sx_json_push(T.talk, m);
        save_talk();
    }
    free(answer);
    if (error && *error) {
        char line[600];
        snprintf(line, sizeof line, _("Writing: no answer: %s"), error);
        T.h.status(line);
    }
    if (T.reload_later) {
        T.reload_later = 0;
        load_talk();
    } else {
        paint_talk();
    }
}

static void answer(void)
{
    size_t n = sx_json_len(T.talk);
    const Persona *p = persona();
    if (!n || !p || strcmp(msg_str(sx_json_at(T.talk, n - 1), "role"), "user"))
        return;
    SxJson *last = sx_json_at(T.talk, n - 1), *target = sx_json_get(last, "target");
    size_t where = (size_t) sx_json_int(sx_json_get(target, "at"), sx_json_int(sx_json_get(target, "cursor"), 0));
    char *system = system_text(p, where);
    if (!system)
        return;
    /* the latest messages, at most 12, as many as fit next to it with room for the answer */
    long left = (long) (n_ctx() * 0.85 * 3.2) - (long) strlen(system) - (long) strlen(REMINDER);
    size_t from = n > 12 ? n - 12 : 0, first = n;
    for (size_t i = n; i-- > from;) {
        long k = (long) strlen(msg_str(sx_json_at(T.talk, i), "content"));
        if (first < n && k > left)
            break;
        first = i;
        left -= k;
    }
    if (first < n - 1 && !strcmp(msg_str(sx_json_at(T.talk, first), "role"), "assistant"))
        first++;
    SxJson *req = sx_json_new_object(), *msgs = sx_json_new_array();
    SxJson *sm = sx_json_new_object();
    sx_json_set(sm, "role", sx_json_new_string("system"));
    sx_json_set(sm, "content", sx_json_new_string(system));
    sx_json_push(msgs, sm);
    free(system);
    for (size_t i = first; i < n; i++) {
        SxJson *m = sx_json_at(T.talk, i), *o = sx_json_new_object();
        sx_json_set(o, "role", sx_json_new_string(msg_str(m, "role")));
        if (i == n - 1) {
            char *c = NULL;
            if (asprintf(&c, "%s\n\n%s", msg_str(m, "content"), REMINDER) < 0)
                c = NULL;
            sx_json_set(o, "content", sx_json_new_string(c ? c : msg_str(m, "content")));
            free(c);
        } else {
            sx_json_set(o, "content", sx_json_new_string(msg_str(m, "content")));
        }
        sx_json_push(msgs, o);
    }
    sx_json_set(req, "messages", msgs);
    sx_json_set(req, "stream", sx_json_new_bool(1));
    const char *style = msg_str(last, "style");
    int st = !strcasecmp(style, "Factual") ? 1 : !strcasecmp(style, "Creative") ? 2 : !strcasecmp(style, "Story") ? 3 : 0;
    app_controls(req, p, st, sx_check_get(T.think));
    char *body = sx_json_write(req, 0);
    sx_json_free(req);
    free(T.live);
    T.live = NULL;
    T.live_i = chat_add(T.view, CHAT_MODEL, "");
    chat_to_end(T.view);
    static const StreamCalls CALLS = { .piece = on_piece, .thinking = on_thinking, .done = on_done };
    T.stream = body ? stream_start(T.app, body, &CALLS) : NULL;
    free(body);
    if (T.stream) {
        busy(1);
    } else {
        chat_remove(T.view, T.live_i);
        T.h.status(_("Writing: no answer: the model couldn't be asked"));
    }
}

/* no model yet: the persona's own started, then asked once it answers */
static void wait_tick(SxApp *app, void *d)
{
    (void) app;
    (void) d;
    T.waiting = 0;
    if (!T.win)
        return;
    if (*app_running() && !app_starting()) {
        answer();
        return;
    }
    if (++T.waited > 360) {             /* three minutes */
        T.h.status(_("Writing: the model didn't come up"));
        if (T.reload_later) {
            T.reload_later = 0;
            load_talk();
        }
        busy(0);
        return;
    }
    T.waiting = sx_after(T.app, 500, wait_tick, NULL);
}

static void when_ready(void)
{
    if (*app_running() && !app_starting()) {
        answer();
        return;
    }
    if (!app_starting()) {
        char why[300] = "";
        if (app_start_for(persona(), why, sizeof why)) {
            char line[500];
            snprintf(line, sizeof line, _("Writing: %s"), *why ? why : _("the model couldn't be started"));
            T.h.status(line);
            return;
        }
    }
    T.waited = 0;
    busy(1);
    T.waiting = sx_after(T.app, 500, wait_tick, NULL);
}

/* a message: the box's text (given NULL), or a chat template's prompt with its style and name */
static void send_with(const char *given, const char *style, const char *label)
{
    if (T.stream || T.waiting || T.npass || !*T.h.file() || !persona())
        return;
    char *text = strdup(given ? given : sx_textbox_get(T.input));
    if (!text)
        return;
    sx_trim(text);
    if (!*text) {
        free(text);
        return;
    }
    T.h.save();
    char *ft = T.h.text();
    if (!ft)
        ft = strdup("");
    size_t a, b;
    int sel = sx_code_selection(T.h.editor, &a, &b) && b > a;
    a = T.h.to_file(a);                 /* places in the file's text (changes waiting left out) */
    b = T.h.to_file(b);
    if (b > strlen(ft))
        b = strlen(ft);
    sel = sel && b > a;
    SxJson *target = sx_json_new_object();
    sx_json_set(target, "file", sx_json_new_string(T.h.file()));
    char *content = NULL, *shown = NULL;
    if (sel) {
        char *piece = strndup(ft + a, b - a);
        sx_json_set(target, "at", sx_json_new_int((long long) a));
        sx_json_set(target, "text", sx_json_new_string(piece ? piece : ""));
        if (asprintf(&content, "%s\n\nThe selected passage:\n<selected>\n%s\n</selected>", text, piece ? piece : "") < 0)
            content = NULL;
        if (asprintf(&shown, _("%s%s%s\n\n(on the selection, %d words)"), label && *label ? label : "",
                     label && *label ? ": " : "", text, wr_words(piece ? piece : "")) < 0)
            shown = NULL;
        free(piece);
    } else {
        size_t from = a > 200 ? a - 200 : 0;
        while (from > 0 && ((unsigned char) ft[from] & 0xc0) == 0x80)
            from++;
        sx_json_set(target, "cursor", sx_json_new_int((long long) a));
        if (asprintf(&content, "%s\n\n(Nothing is selected. The cursor is right after: «…%.*s»)", text,
                     (int) (a - from), ft + from) < 0)
            content = NULL;
        if (asprintf(&shown, "%s%s%s", label && *label ? label : "", label && *label ? ": " : "", text) < 0)
            shown = NULL;
    }
    SxJson *m = sx_json_new_object();
    sx_json_set(m, "role", sx_json_new_string("user"));
    sx_json_set(m, "content", sx_json_new_string(content ? content : text));
    sx_json_set(m, "shown", sx_json_new_string(shown ? shown : text));
    sx_json_set(m, "time", sx_json_new_double((double) time(NULL)));
    sx_json_set(m, "target", target);
    sx_json_set(m, "style", sx_json_new_string(style ? style : ""));
    sx_json_push(T.talk, m);
    free(content);
    free(shown);
    free(text);
    free(ft);
    save_talk();
    if (!given)
        sx_textbox_set(T.input, "");
    paint_talk();
    when_ready();
}

static void send(void)
{
    send_with(NULL, "", "");
}

static void send_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    send();
}

/* ---- templates: writing/templates/<name>.txt, "name:", "on: chat|passage|review", "style:", an
 * empty line, the prompt (AIcove's format). AIcove's three defaults are written once; one you
 * deleted stays deleted (.made lists those written) ---- */
static void tmpl_dir(char *out, size_t n)
{
    char d[1100];
    wr_dir(d, sizeof d);
    snprintf(out, n, "%s/templates", d);
}

static int tmpl_order(const void *x, const void *y)
{
    const struct Tmpl *a = x, *b = y;
    int ia = 99, ib = 99;
    for (int i = 0; i < (int) (sizeof TEMPLATES / sizeof TEMPLATES[0]); i++) {
        if (!strcmp(a->name, TEMPLATES[i].name))
            ia = i;
        if (!strcmp(b->name, TEMPLATES[i].name))
            ib = i;
    }
    return ia != ib ? ia - ib : strcasecmp(a->name, b->name);
}

static void tmpl_load(void)
{
    for (int i = 0; i < T.ntm; i++)
        free(T.tm[i].prompt);
    free(T.tm);
    T.tm = NULL;
    T.ntm = 0;
    char dir[1200], made_path[1300], path[1600];
    tmpl_dir(dir, sizeof dir);
    sx_mkdirs(dir, 0755);
    snprintf(made_path, sizeof made_path, "%s/.made", dir);
    char made[4096] = "";
    FILE *f = fopen(made_path, "re");
    if (f) {
        size_t k = fread(made, 1, sizeof made - 1, f);
        made[k] = 0;
        fclose(f);
    }
    int changed = 0;
    for (int i = 0; i < (int) (sizeof TEMPLATES / sizeof TEMPLATES[0]); i++) {
        char line[200];
        snprintf(line, sizeof line, "%s\n", TEMPLATES[i].name);
        if (strstr(made, line))
            continue;
        snprintf(path, sizeof path, "%s/%s.txt", dir, TEMPLATES[i].name);
        struct stat st;
        if (stat(path, &st) && (f = fopen(path, "we"))) {
            fprintf(f, "name: %s\non: %s\nstyle: %s\n\n%s\n", TEMPLATES[i].name, TEMPLATES[i].on, TEMPLATES[i].style,
                    TEMPLATES[i].prompt);
            fclose(f);
        }
        strncat(made, line, sizeof made - strlen(made) - 1);
        changed = 1;
    }
    if (changed && (f = fopen(made_path, "we"))) {
        fputs(made, f);
        fclose(f);
    }
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (e->d_name[0] == '.' || l < 5 || strcmp(e->d_name + l - 4, ".txt"))
            continue;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        char *text = NULL;
        size_t cap = 0;
        f = fopen(path, "re");
        if (!f)
            continue;
        ssize_t got = getdelim(&text, &cap, '\0', f);
        fclose(f);
        if (got <= 0) {
            free(text);
            continue;
        }
        struct Tmpl t = { "", "chat", "", NULL };
        snprintf(t.name, sizeof t.name, "%.*s", (int) (l - 4), e->d_name);
        char *body = strstr(text, "\n\n");
        if (body)
            *body = 0;
        for (char *save = NULL, *ln = strtok_r(text, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
            char *colon = strchr(ln, ':');
            if (!colon)
                continue;
            *colon = 0;
            char *k = sx_trim(ln), *v = sx_trim(colon + 1);
            if (!strcasecmp(k, "name") && *v)
                snprintf(t.name, sizeof t.name, "%s", v);
            else if (!strcasecmp(k, "on"))
                snprintf(t.on, sizeof t.on, "%s", !strcmp(v, "passage") || !strcmp(v, "review") ? v : "chat");
            else if (!strcasecmp(k, "style"))
                snprintf(t.style, sizeof t.style, "%s", v);
        }
        t.prompt = body ? strdup(body + 2) : NULL;
        if (t.prompt)
            sx_trim(t.prompt);
        free(text);
        if (!t.prompt || !*t.prompt) {
            free(t.prompt);
            continue;
        }
        struct Tmpl *m = realloc(T.tm, sizeof *m * (size_t) (T.ntm + 1));
        if (!m) {
            free(t.prompt);
            break;
        }
        T.tm = m;
        T.tm[T.ntm++] = t;
    }
    if (d)
        closedir(d);
    if (T.ntm)
        qsort(T.tm, (size_t) T.ntm, sizeof *T.tm, tmpl_order);
    const char *items[64];
    static char names[64][160];
    int n = 0;
    for (int i = 0; i < T.ntm && n < 64; i++, n++) {
        snprintf(names[n], sizeof names[n], "%s%s", T.tm[i].name,
                 !strcmp(T.tm[i].on, "passage") ? " ✎" : !strcmp(T.tm[i].on, "review") ? _(" (notes)") : "");
        items[n] = names[n];
    }
    sx_dropdown_set_items(T.tmpl, items, n, n ? 0 : -1);
}

/* ---- a passage template: one request per passage, its rewrite as changes ---- */
static void pass_next(void);

static void pass_piece(const char *text, void *data)
{
    (void) data;
    if (!T.win)
        return;
    size_t a = T.live ? strlen(T.live) : 0, b = strlen(text);
    char *m = realloc(T.live, a + b + 1);
    if (m) {
        memcpy(m + a, text, b + 1);
        T.live = m;
    }
}

static void pass_end(const char *why)
{
    struct Tmpl *t = T.pass_tmpl >= 0 && T.pass_tmpl < T.ntm ? &T.tm[T.pass_tmpl] : NULL;
    char note[500];
    snprintf(note, sizeof note, _("%s over %d passages: → %d changes put into the text%s%s"), t ? t->name : "",
             T.ipass, T.pass_added, why ? " · " : "", why ? why : "");
    const Persona *p = persona();
    SxJson *m = sx_json_new_object();       /* the talk keeps what happened */
    sx_json_set(m, "role", sx_json_new_string("assistant"));
    sx_json_set(m, "content", sx_json_new_string(note));
    sx_json_set(m, "shown", sx_json_new_string(note));
    sx_json_set(m, "time", sx_json_new_double((double) time(NULL)));
    sx_json_set(m, "name", sx_json_new_string(p ? p->name : ""));
    sx_json_push(T.talk, m);
    save_talk();
    free(T.pass_at);
    free(T.pass_len);
    free(T.pass_text);
    T.pass_at = T.pass_len = NULL;
    T.pass_text = NULL;
    T.npass = 0;
    busy(0);
    paint_talk();
    T.h.status(note);
}

static void pass_done(const char *error, void *data)
{
    (void) data;
    if (!T.win)
        return;
    T.stream = NULL;
    char *answer = T.live ? T.live : strdup("");
    T.live = NULL;
    if (error && *error) {
        free(answer);
        pass_end(error);
        return;
    }
    if (!T.npass)
        free(answer);
    if (!T.npass)
        return;
    if (T.pass_stop) {                  /* stopped: what came before stays */
        free(answer);
        pass_end(_("stopped"));
        return;
    }
    size_t at = T.pass_at[T.ipass], len = T.pass_len[T.ipass];
    char *passage = strndup(T.pass_text + at, len);
    char *nw = sug_rewrite_in(answer);
    if (!nw && passage) {               /* a model that forgot the tags: its answer, if it looks like the passage */
        char *plain = strdup(answer);
        if (plain) {
            sx_trim(plain);
            char *ps = strdup(passage);
            if (ps)
                sx_trim(ps);
            double r = ps && *ps ? (double) strlen(plain) / (double) strlen(ps) : 0;
            if (r > 0.6 && r < 1.6)
                nw = plain;
            else
                free(plain);
            free(ps);
        }
    }
    if (nw && passage && !strcmp(T.pass_file, T.h.file())) {
        size_t lead = 0;
        while (passage[lead] && isspace((unsigned char) passage[lead]))
            lead++;
        char *ps = strdup(passage + lead);
        if (ps) {
            size_t pl = strlen(ps);
            while (pl && isspace((unsigned char) ps[pl - 1]))
                ps[--pl] = 0;
            Sug *items;
            const Persona *p = persona();
            int k = sug_diff(ps, nw, at + lead, p ? p->name : "", &items);
            T.pass_added += k ? T.h.suggest(items, k) : 0;
            sug_free(items, k);
            free(ps);
        }
    }
    free(nw);
    free(passage);
    free(answer);
    T.ipass++;
    pass_next();
}

static void pass_next(void)
{
    if (T.ipass >= T.npass) {
        pass_end(NULL);
        return;
    }
    struct Tmpl *t = &T.tm[T.pass_tmpl];
    char line[200];
    snprintf(line, sizeof line, _("%s: passage %d of %d…"), t->name, T.ipass + 1, T.npass);
    sx_label_set(T.target, line);
    const Persona *p = persona();
    char *who = p ? app_persona_text(p) : NULL, *system = NULL, *user = NULL;
    /* as AIcove: the persona, the rules, (the author's style page), the passage rules */
    if (asprintf(&system, "%s%s%s\n\n%s", who && *who ? who : "", who && *who ? "\n\n" : "", RULES, PASSAGE_RULES) < 0)
        system = NULL;
    free(who);
    char *passage = strndup(T.pass_text + T.pass_at[T.ipass], T.pass_len[T.ipass]);
    if (asprintf(&user, "%s\n\nThe passage:\n\n%s\n\n(Answer with the new version between <rewrite> and </rewrite>, "
                        "nothing else.)", t->prompt, passage ? passage : "") < 0)
        user = NULL;
    free(passage);
    SxJson *req = sx_json_new_object(), *msgs = sx_json_new_array(), *sm = sx_json_new_object(),
           *um = sx_json_new_object();
    sx_json_set(sm, "role", sx_json_new_string("system"));
    sx_json_set(sm, "content", sx_json_new_string(system ? system : ""));
    sx_json_set(um, "role", sx_json_new_string("user"));
    sx_json_set(um, "content", sx_json_new_string(user ? user : ""));
    sx_json_push(msgs, sm);
    sx_json_push(msgs, um);
    free(system);
    free(user);
    sx_json_set(req, "messages", msgs);
    sx_json_set(req, "stream", sx_json_new_bool(1));
    const char *st = t->style;
    app_controls(req, p, !strcasecmp(st, "Factual") ? 1 : !strcasecmp(st, "Creative") ? 2 : !strcasecmp(st, "Story") ? 3 : 0, 0);
    char *body = sx_json_write(req, 0);
    sx_json_free(req);
    free(T.live);
    T.live = NULL;
    static const StreamCalls CALLS = { .piece = pass_piece, .done = pass_done };
    T.stream = body ? stream_start(T.app, body, &CALLS) : NULL;
    free(body);
    if (!T.stream)
        pass_end(_("the model couldn't be asked"));
}

static void pass_start(int ti, size_t from, size_t to)
{
    char *ft = T.h.text();
    if (!ft)
        return;
    T.npass = sug_parts(ft, from, to, &T.pass_at, &T.pass_len);
    if (!T.npass) {
        free(T.pass_at);
        free(T.pass_len);
        free(ft);
        T.h.status(_("Nothing to go over"));
        return;
    }
    T.pass_text = ft;
    T.pass_tmpl = ti;
    T.ipass = T.pass_added = T.pass_stop = 0;
    snprintf(T.pass_file, sizeof T.pass_file, "%s", T.h.file());
    busy(1);
    pass_next();
}

static void whole_answer(int button, void *data)
{
    if (button == 1)
        pass_start((int) (intptr_t) data, 0, (size_t) -1);
}

static void run_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    int ti = sx_dropdown_get(T.tmpl);
    if (ti < 0 || ti >= T.ntm || T.stream || T.waiting || T.npass || !*T.h.file() || !persona())
        return;
    struct Tmpl *t = &T.tm[ti];
    if (!strcmp(t->on, "chat")) {
        send_with(t->prompt, t->style, t->name);
        return;
    }
    if (!strcmp(t->on, "review")) {
        T.h.status(_("Review templates come with Review (not built yet)"));
        return;
    }
    if (!*app_running()) {
        T.h.status(_("Start a model first (send a message, or the chat window's Start)"));
        return;
    }
    T.h.save();
    size_t a, b;
    if (sx_code_selection(T.h.editor, &a, &b) && b > a) {   /* the selection: no question */
        pass_start(ti, T.h.to_file(a), T.h.to_file(b));
        return;
    }
    char *ft = T.h.text();
    size_t *s = NULL, *l = NULL;
    int n = ft ? sug_parts(ft, 0, (size_t) -1, &s, &l) : 0;
    free(s);
    free(l);
    free(ft);
    char q[300];
    snprintf(q, sizeof q, _("Nothing is selected: %s goes over the whole chapter (%d passages, one request each)."),
             t->name, n);
    static const char *const B[] = { N_("Cancel"), N_("Go") };
    const char *bb[2] = { _(B[0]), _(B[1]) };
    sx_ask(T.app, T.win, t->name, q, bb, 2, whole_answer, (void *) (intptr_t) ti);
}

static void tdir_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    char dir[1200];
    tmpl_dir(dir, sizeof dir);
    char *argv[] = { "xdg-open", dir, NULL };   /* the desktop\'s file manager */
    sx_spawn(argv, NULL);
}

static void stop_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (T.npass)                        /* a template going over passages: no more */
        T.pass_stop = 1;
    if (T.stream)
        stream_stop(T.stream);
    if (T.waiting) {
        sx_after_cancel(T.app, T.waiting);
        T.waiting = 0;
        busy(0);
    }
}

static void fresh_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (T.stream || T.waiting)
        return;
    if (*T.talk_file)
        unlink(T.talk_file);
    load_talk();
}

static void think_changed(SxWidget *w, void *d)
{
    (void) d;
    state_put("think", sx_check_get(w) ? "on" : "off");
}

int talk_key(KeySym ks, unsigned state)
{
    if (!T.win || !T.shown || T.win->focus != T.input)
        return 0;
    if ((ks == XK_Return || ks == XK_KP_Enter) && !(state & (ShiftMask | ControlMask))) {
        send();
        return 1;
    }
    return 0;
}

/* ---- the grip on the box's top edge: dragged up, a taller box (remembered) ---- */
#include <X11/cursorfont.h>
typedef struct {
    SxWidget base;
    int from_y, from_h;
    Cursor arrows;
} Grip;

static void grip_paint(SxWidget *w, SxCanvas *c)
{
    Grip *g = (Grip *) w;
    SxApp *a = w->win->app;
    if (!g->arrows)
        g->arrows = XCreateFontCursor(a->dpy, XC_sb_v_double_arrow);
    if (w->hover || w->pressed)
        XDefineCursor(a->dpy, w->win->win, g->arrows);
    else
        XUndefineCursor(a->dpy, w->win->win);
    int bw = sx_px(a, 36), bh = sx_px(a, 3);
    sx_rrect(c, w->hover || w->pressed ? &a->theme.accent : &a->theme.border, w->x + (w->w - bw) / 2,
             w->y + (w->h - bh) / 2, bw, bh, bh / 2);
}

static void grip_size(SxWidget *w, int *width, int *height)
{
    *width = sx_px(w->win->app, 100);
    *height = sx_px(w->win->app, 8);
}

static void grip_press(SxWidget *w, int x, int y, int button)
{
    (void) x;
    Grip *g = (Grip *) w;
    if (button != 1)
        return;
    g->from_y = w->y + y;
    g->from_h = T.input->h;
}

static void grip_drag(SxWidget *w, int x, int y)
{
    (void) x;
    Grip *g = (Grip *) w;
    SxApp *a = w->win->app;
    int h = g->from_h + (g->from_y - (w->y + y)), least = sx_px(a, 40);
    if (h < least)
        h = least;
    T.input_h = (int) ((long) h * 1000 / sx_px(a, 1000));
    sx_window_relayout(w->win);
}

static void grip_release(SxWidget *w, int x, int y, int inside)
{
    (void) w; (void) x; (void) y; (void) inside;
    char v[32];
    snprintf(v, sizeof v, "%d", T.input_h);
    state_put("input", v);
}

static void grip_destroy(SxWidget *w)
{
    Grip *g = (Grip *) w;
    if (g->arrows)
        XFreeCursor(w->win->app->dpy, g->arrows);
}

static const SxClass GRIP = { .name = "grip", .paint = grip_paint, .size = grip_size, .press = grip_press,
                              .drag = grip_drag, .release = grip_release, .destroy = grip_destroy };

/* ---- the panel ---- */
void talk_place(int x, int y, int w, int h)
{
    if (!T.win)
        return;
    SxApp *a = T.app;
    int p = sx_px(a, a->theme.padding > 0 ? a->theme.padding : 8), ch = sx_control_height(a);
    int sh = sx_font_height(a->font_small) + sx_px(a, 4), bw, bh;
    sx_widget_place(T.persona, x, y, w, ch);
    y += ch + p / 2;
    sx_widget_place(T.state, x, y, w, sh);
    y += sh + p / 2;
    {                                   /* the templates: [which ▾] [Run] [… their folder] */
        int rw, rh2, dw, dh;
        sx_widget_size(T.run, &rw, &rh2);
        sx_widget_size(T.tdir, &dw, &dh);
        if (dw < ch)
            dw = ch;
        sx_widget_place(T.tdir, x + w - dw, y, dw, ch);
        sx_widget_place(T.run, x + w - dw - p / 2 - rw, y, rw, ch);
        sx_widget_place(T.tmpl, x, y, w - dw - rw - p, ch);
        y += ch + p / 2;
        h -= ch + p / 2;
    }
    int ih = sx_px(a, T.input_h > 0 ? T.input_h : 84), bottom = y + h - (ch + p / 2 + sh + p / 2);
    int vh = bottom - y - ih - sh - 2 * p - ch;
    if (vh < 40) {                      /* never so tall that the talk goes */
        ih -= 40 - vh;
        vh = 40;
    }
    sx_widget_place(T.view, x, y, w, vh > 40 ? vh : 40);
    y += (vh > 40 ? vh : 40) + p / 2;
    sx_widget_place(T.target, x, y, w, sh);
    y += sh + p / 2;
    sx_widget_place(T.grip, x, y - p / 2 - sx_px(a, 4), w, sx_px(a, 8));
    sx_widget_place(T.input, x, y, w, ih);
    y += ih + p;
    sx_widget_size(T.fresh, &bw, &bh);
    sx_widget_place(T.fresh, x, y, bw, ch);
    int tx = x + bw + p;
    sx_widget_size(T.think, &bw, &bh);
    sx_widget_place(T.think, tx, y, bw, ch);
    sx_widget_size(T.send, &bw, &bh);
    if (bw < sx_px(a, 90))
        bw = sx_px(a, 90);
    sx_widget_place(T.send, x + w - bw, y, bw, ch);
    sx_widget_place(T.stop, x + w - bw, y, bw, ch);
}

int talk_shown(void)
{
    return T.shown;
}

void talk_show(int on)
{
    T.shown = on;
    state_put("panel", on ? "on" : "off");
    talk_widgets(on);
}

void talk_widgets(int on)
{
    SxWidget *all[] = { T.persona, T.state, T.view, T.target, T.input, T.grip, T.fresh, T.think, T.tmpl, T.run, T.tdir };
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++)
        if (all[i])
            sx_widget_show(all[i], on);
    sx_widget_show(T.send, on && !T.stream && !T.waiting);
    sx_widget_show(T.stop, on && (T.stream || T.waiting));
}

static void view_action(SxWidget *w, int i, int action, void *data)
{
    (void) data;
    if (action == CHAT_A_COPY && i >= 0 && i < chat_count(w)) {
        sx_clip_set(T.app, chat_text(w, i), 0);
        T.h.status(_("Copied"));
    }
}

void talk_init(SxApp *app, SxWindow *win, const TalkHost *host)
{
    memset(&T, 0, sizeof T);
    T.app = app;
    T.win = win;
    T.h = *host;
    T.np = personas_load(&T.ps);
    const char **names = calloc((size_t) (T.np ? T.np : 1), sizeof *names);
    for (int i = 0; names && i < T.np; i++)
        names[i] = T.ps[i].name;
    T.persona = sx_dropdown_new(win, names, T.np, T.np ? 0 : -1);
    free(names);
    sx_widget_on_change(T.persona, persona_changed, NULL);
    T.state = sx_label_new(win, "", SX_LABEL_SMALL);
    static const char *const NONE[] = { "" };
    T.tmpl = sx_dropdown_new(win, NONE, 0, -1);
    T.run = sx_button_new(win, _("Run"), SX_BUTTON_NORMAL);
    sx_widget_on_change(T.run, run_clicked, NULL);
    T.tdir = sx_button_new(win, "…", SX_BUTTON_NORMAL);
    sx_widget_tip(T.tdir, _("The templates' folder: one text file each (name:, on: chat|passage|review, style:, "
                            "an empty line, the prompt)"));
    sx_widget_on_change(T.tdir, tdir_clicked, NULL);
    tmpl_load();
    T.view = chat_new(win, _("Talk about this chapter."));
    chat_copy_only(T.view);
    chat_on_action(T.view, view_action, NULL);
    T.target = sx_label_new(win, "", SX_LABEL_SMALL);
    T.input = sx_textbox_new(win, "", 3);
    sx_textbox_wrap(T.input, 1);
    Grip *g = calloc(1, sizeof *g);
    if (g) {
        g->base.cls = &GRIP;
        g->base.visible = 1;
        sx_window_add(win, &g->base);
        sx_widget_tip(&g->base, _("Drag: a taller or shorter box"));
        T.grip = &g->base;
    }
    char ih[16];
    state_get("input", ih, sizeof ih);
    T.input_h = atoi(ih);
    T.fresh = sx_button_new(win, _("New talk"), SX_BUTTON_NORMAL);
    sx_widget_on_change(T.fresh, fresh_clicked, NULL);
    char think[16];
    state_get("think", think, sizeof think);
    T.think = sx_check_new(win, _("Think"), !strcmp(think, "on"));
    sx_widget_on_change(T.think, think_changed, NULL);
    T.send = sx_button_new(win, _("Send"), SX_BUTTON_ACCENT);
    sx_widget_on_change(T.send, send_clicked, NULL);
    T.stop = sx_button_new(win, _("Stop"), SX_BUTTON_NORMAL);
    sx_widget_on_change(T.stop, stop_clicked, NULL);
    char panel[16];
    state_get("panel", panel, sizeof panel);
    T.talk = sx_json_new_array();
    talk_show(strcmp(panel, "off") != 0);
    T.ticker = sx_after(app, 300, tick, NULL);
}

void talk_close(void)
{
    if (T.stream)
        stream_stop(T.stream);      /* its done comes after: nothing of the window used then */
    T.stream = NULL;
    if (T.waiting)
        sx_after_cancel(T.app, T.waiting);
    if (T.ticker)
        sx_after_cancel(T.app, T.ticker);
    sx_json_free(T.talk);
    free(T.live);
    personas_free(T.ps, T.np);
    memset(&T, 0, sizeof T);
}
