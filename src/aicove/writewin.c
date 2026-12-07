/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The Writing window, as AIcove's Writing tab (its first part): a project chosen at the top, its
 * chapters on the left (number, title, words, draft or done), the chapter on the right. What you
 * type is written to its file within a minute, and when you leave the chapter, the project or the
 * window, or press Ctrl+S; with "Keep versions" on, leaving makes a git commit of what changed.
 * Import takes pasted text or a file (HTML, PDF, Markdown, text) and splits it into chapters.
 * Not yet: the talk with a persona, suggestions, review, story memory, export. */
#define _GNU_SOURCE
#include "chooser.h"
#include "writewin.h"
#include "writing.h"
#include "export.h"
#include "talk.h"
#include "suggest.h"
#include "memory.h"
#include "memwin.h"
#include <stdint.h>
#include "../settings/sys.h"
#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define SAVE_EVERY 60000            /* ms: changed text is written to its file once a minute */
#define COUNT_AFTER 1000            /* ms without typing before word counts and labels catch up */

static struct {
    SxApp *app;
    SxWindow *win;
    WrProject *pr;                  /* all projects, by title */
    int np, cur;                    /* the one shown (-1 none) */
    SxWidget *projects, *menu_btn, *folder_btn, *post_btn, *talk_btn, *list, *editor, *status;
    SxWidget *rtabs;                    /* the right panel: Talk | Memory */
    int rtab;
    SxWidget *new_ch, *del_ch, *up, *down, *done;
    /* changes waiting (suggest.c): marks in the editor, two each (old, new); who and when of each */
    SxWidget *s_lbl, *s_prev, *s_next, *s_take, *s_no, *s_edit, *s_take_all, *s_no_all;
    struct { char by[128]; double time; } *smeta;
    int n_sug, cur_sug, sug_decided, sug_timer;
    char file[16];                  /* the chapter in the editor ("" none) */
    char *saved_text;               /* its text as in the file */
    int uncommitted, loading, save_timer, count_timer, total;
    char **labels;
    int nlabels;
} W;

static int pad(void) { return sx_px(W.app, W.app->theme.padding > 0 ? W.app->theme.padding : 8); }
static WrProject *project(void) { return W.cur >= 0 && W.cur < W.np ? &W.pr[W.cur] : NULL; }

/* ---- changes waiting: the editor holds the chapter with each change's new text right after its
 * old text (old: struck, new: on an accent ground); the file has only what's taken ---- */
static SxCodeMark *marks_now(int *n)
{
    int k = sx_code_marks_get(W.editor, NULL, 0);
    SxCodeMark *m = calloc((size_t) (k ? k : 1), sizeof *m);
    *n = m ? sx_code_marks_get(W.editor, m, k) : 0;
    return m;
}

/* the chapter as its file has it: the editor's text without the new parts */
static char *file_text(void)
{
    char *t = sx_code_get(W.editor);
    if (!t || !W.n_sug)
        return t;
    int nm;
    SxCodeMark *m = marks_now(&nm);
    size_t n = strlen(t);
    char *keep = malloc(n + 1);
    if (!keep) {
        free(m);
        return t;
    }
    memset(keep, 1, n);
    for (int i = 1; i < nm; i += 2)
        for (size_t k = m[i].from; k < m[i].to && k < n; k++)
            keep[k] = 0;
    size_t w = 0;
    for (size_t k = 0; k < n; k++)
        if (keep[k])
            t[w++] = t[k];
    t[w] = 0;
    free(keep);
    free(m);
    return t;
}

/* a place in the editor as a place in the file (inside a new part: where it begins) */
static size_t to_file(size_t off)
{
    int nm;
    SxCodeMark *m = marks_now(&nm);
    size_t minus = 0;
    for (int i = 1; i < nm; i += 2) {
        if (m[i].to <= off)
            minus += m[i].to - m[i].from;
        else if (m[i].from < off)
            minus += off - m[i].from;
    }
    free(m);
    return off - minus;
}

/* the changes as they are now (file places), who and when kept; how many */
static int sug_now(Sug **out)
{
    int nm;
    SxCodeMark *m = marks_now(&nm);
    char *t = sx_code_get(W.editor);
    Sug *v = calloc((size_t) (W.n_sug ? W.n_sug : 1), sizeof *v);
    int n = 0;
    for (int i = 0; v && t && i < W.n_sug && 2 * i + 1 < nm; i++) {
        SxCodeMark *o = &m[2 * i], *nw = &m[2 * i + 1];
        if (o->to <= o->from && nw->to <= nw->from)
            continue;                   /* nothing left of it */
        v[n].at = to_file(o->from);
        v[n].old = strndup(t + o->from, o->to > o->from ? o->to - o->from : 0);
        v[n].new_ = strndup(t + nw->from, nw->to > nw->from ? nw->to - nw->from : 0);
        snprintf(v[n].by, sizeof v[n].by, "%s", W.smeta[i].by);
        v[n].time = W.smeta[i].time;
        n++;
    }
    free(t);
    free(m);
    *out = v;
    return n;
}

static int by_at(const void *a, const void *b)
{
    const Sug *x = a, *y = b;
    return x->at < y->at ? -1 : x->at > y->at;
}

static void sug_bar(void);

/* the editor anew: the file's text with these changes laid in (sorted, none over another) */
static void lay_in(const char *ft, Sug *s, int n)
{
    if (n)
        qsort(s, (size_t) n, sizeof *s, by_at);
    size_t fl = strlen(ft), cap = fl + 1;
    for (int i = 0; i < n; i++)
        cap += strlen(s[i].new_);
    char *doc = malloc(cap);
    SxCodeMark *m = calloc((size_t) (2 * n + 1), sizeof *m);
    free(W.smeta);
    W.smeta = calloc((size_t) (n ? n : 1), sizeof *W.smeta);
    if (!doc || !m || !W.smeta) {
        free(doc);
        free(m);
        return;
    }
    size_t pos = 0, d = 0;
    int k = 0;
    for (int i = 0; i < n; i++) {
        size_t ol = strlen(s[i].old);
        if (s[i].at < pos || s[i].at + ol > fl)
            continue;                   /* over the one before, or not there */
        memcpy(doc + d, ft + pos, s[i].at - pos);
        d += s[i].at - pos;
        m[2 * k] = (SxCodeMark) { d, d + ol, SX_MARK_OLD };
        memcpy(doc + d, ft + s[i].at, ol);
        d += ol;
        size_t nl = strlen(s[i].new_);
        m[2 * k + 1] = (SxCodeMark) { d, d + nl, SX_MARK_NEW };
        memcpy(doc + d, s[i].new_, nl);
        d += nl;
        pos = s[i].at + ol;
        snprintf(W.smeta[k].by, sizeof W.smeta[k].by, "%s", s[i].by);
        W.smeta[k].time = s[i].time;
        k++;
    }
    memcpy(doc + d, ft + pos, fl - pos);
    d += fl - pos;
    doc[d] = 0;
    W.loading = 1;
    sx_code_set(W.editor, doc);
    sx_code_marks(W.editor, m, 2 * k);
    W.loading = 0;
    W.n_sug = k;
    W.cur_sug = k ? 0 : -1;
    free(doc);
    free(m);
    sug_bar();
}

/* the chapter's file text with its saved changes (those still to be found) into the editor */
static int lay_in_saved(const WrProject *p, const char *file, const char *ft)
{
    Sug *s;
    int n = sug_load(p, file, ft, &s), k = 0, gone = 0;
    for (int i = 0; i < n; i++) {
        long at = sug_locate(ft, &s[i]);
        if (at < 0) {
            gone++;
            free(s[i].old);
            free(s[i].new_);
            continue;
        }
        s[i].at = (size_t) at;
        s[k++] = s[i];
    }
    lay_in(ft, s, k);
    sug_free(s, k);
    return gone;
}

static void commas(int n, char *out, size_t len)
{
    char d[32];
    snprintf(d, sizeof d, "%d", n);
    size_t k = 0, l = strlen(d);
    for (size_t i = 0; i < l && k + 2 < len; i++) {
        out[k++] = d[i];
        if ((l - i - 1) % 3 == 0 && i + 1 < l)
            out[k++] = ',';
    }
    out[k] = 0;
}

static void show_status(const char *note)
{
    if (!W.status)
        return;
    if (!*W.file) {
        sx_label_set(W.status, project() ? "" : _("No project yet: New project… or Import…"));
        return;
    }
    char *now = file_text(), c[32], t[32], line[400];
    commas(wr_words(wr_body_of(now ? now : "")), c, sizeof c);
    commas(W.total, t, sizeof t);
    int unsaved = now && W.saved_text && strcmp(now, W.saved_text);
    snprintf(line, sizeof line, _("This chapter %s words · all chapters %s words · %s"), c, t,
             note ? note : unsaved ? _("not saved yet: within a minute, or Ctrl+S") : _("saved"));
    sx_label_set(W.status, line);
    free(now);
}

/* ---- saving ---- */
/* The editor's text into its file (no commit). */
static void save(void)
{
    if (W.save_timer) {
        sx_after_cancel(W.app, W.save_timer);
        W.save_timer = 0;
    }
    WrProject *p = project();
    if (!p || !*W.file)
        return;
    char *text = file_text();
    if (text && (!W.saved_text || strcmp(text, W.saved_text))) {
        int err = wr_save_chapter(p, W.file, text);
        if (err) {
            char m[300];
            snprintf(m, sizeof m, _("The chapter could not be saved: %s"), strerror(err));
            show_status(m);
            free(text);
            return;
        }
        W.total += wr_words(wr_body_of(text)) - wr_words(wr_body_of(W.saved_text ? W.saved_text : ""));
        free(W.saved_text);
        W.saved_text = text;
        W.uncommitted = 1;
        text = NULL;
    }
    free(text);
    Sug *s;                             /* the changes waiting, as they are now */
    int n = sug_now(&s);
    sug_save(p, W.file, W.saved_text ? W.saved_text : "", s, n);
    sug_free(s, n);
    show_status(NULL);
}

static void say_error(char *error)
{
    if (error && *error)
        show_status(error);
    free(error);
}

/* Save, and with git on make the commit for what was done. Called when leaving a chapter, the
 * project or the window, and by Ctrl+S. */
static void leave(const char *note)
{
    save();
    WrProject *p = project();
    if (p && W.uncommitted) {
        char title[300];
        wr_title_of(W.saved_text ? W.saved_text : "", W.file, title, sizeof title);
        say_error(wr_commit(p, title));
        W.uncommitted = 0;
    }
    if (note)
        show_status(note);
}

/* ---- the chapters ---- */
static void fill_list(const char *select);

/* ---- the bar over the editor while changes wait: N waiting · this one: “old” → “new”, by X ---- */
static void short_piece(const char *s, char *out, size_t n)  /* one line, about 40 letters */
{
    if (!*s) {
        snprintf(out, n, "%s", _("nothing"));
        return;
    }
    int only_space = 1;
    for (const char *p = s; *p; p++)
        only_space &= *p == ' ' || *p == '\n';
    if (only_space) {
        snprintf(out, n, "%s", strchr(s, '\n') ? "¶" : _("space"));
        return;
    }
    size_t k = 0, chars = 0;
    for (const char *p = s; *p && k + 5 < n && chars < 40; p++) {
        out[k++] = *p == '\n' ? ' ' : *p;
        if (((unsigned char) *p & 0xc0) != 0x80)
            chars++;
    }
    while (k && ((unsigned char) out[k - 1] & 0xc0) == 0x80)
        k--;
    if (k && (unsigned char) out[k - 1] >= 0xc0)
        k--;
    out[k] = 0;
    if (strlen(s) > k)
        snprintf(out + k, n - k, "…");
}

static void sug_bar(void)
{
    if (!W.s_lbl)
        return;
    int on = W.n_sug > 0;
    SxWidget *all[] = { W.s_lbl, W.s_prev, W.s_next, W.s_take, W.s_no, W.s_edit, W.s_take_all, W.s_no_all };
    for (int i = 0; i < 8; i++)
        sx_widget_show(all[i], on);
    if (on) {
        if (W.cur_sug < 0 || W.cur_sug >= W.n_sug)
            W.cur_sug = 0;
        int nm;
        SxCodeMark *m = marks_now(&nm);
        char *t = sx_code_get(W.editor), o[200] = "", n[200] = "", line[700];
        if (t && 2 * W.cur_sug + 1 < nm) {
            SxCodeMark *a = &m[2 * W.cur_sug], *b = &m[2 * W.cur_sug + 1];
            char *os = strndup(t + a->from, a->to > a->from ? a->to - a->from : 0);
            char *ns = strndup(t + b->from, b->to > b->from ? b->to - b->from : 0);
            short_piece(os ? os : "", o, sizeof o);
            short_piece(ns ? ns : "", n, sizeof n);
            free(os);
            free(ns);
        }
        const char *by = W.smeta ? W.smeta[W.cur_sug].by : "";
        snprintf(line, sizeof line, _("%d changes waiting · this one: “%s” → “%s”%s%s"), W.n_sug, o, n,
                 *by ? _(", by ") : "", by);
        sx_label_set(W.s_lbl, line);
        sx_code_mark_current(W.editor, 2 * W.cur_sug + 1);
        free(t);
        free(m);
    } else {
        sx_code_mark_current(W.editor, -1);
    }
    if (W.win)
        sx_window_relayout(W.win);
}

static void sug_go(int i)               /* to change i: its new text selected, in view */
{
    if (!W.n_sug) {                     /* none left: the bar goes */
        sug_bar();
        return;
    }
    W.cur_sug = (i % W.n_sug + W.n_sug) % W.n_sug;
    int nm;
    SxCodeMark *m = marks_now(&nm);
    if (2 * W.cur_sug + 1 < nm) {
        SxCodeMark *a = &m[2 * W.cur_sug], *b = &m[2 * W.cur_sug + 1];
        size_t from = a->from < b->from ? a->from : b->from, to = b->to > a->to ? b->to : a->to;
        sx_code_select_bytes(W.editor, from, to);
    }
    free(m);
    sug_bar();
}

/* change i gone from the list (its text as it is now) */
static void sug_drop(int i)
{
    int nm;
    SxCodeMark *m = marks_now(&nm);
    if (2 * i + 1 < nm) {
        memmove(&m[2 * i], &m[2 * i + 2], sizeof *m * (size_t) (nm - 2 * i - 2));
        sx_code_marks(W.editor, m, nm - 2);
    }
    free(m);
    if (i < W.n_sug - 1)
        memmove(&W.smeta[i], &W.smeta[i + 1], sizeof *W.smeta * (size_t) (W.n_sug - i - 1));
    W.n_sug--;
    W.sug_decided = 1;
    if (W.cur_sug >= W.n_sug)
        W.cur_sug = W.n_sug - 1;
}

static void typed(SxWidget *w, void *d);

/* take (its old text goes) or decline (its new text goes) change i */
static void sug_decide(int i, int take)
{
    int nm;
    SxCodeMark *m = marks_now(&nm);
    if (i < 0 || 2 * i + 1 >= nm) {
        free(m);
        return;
    }
    SxCodeMark gone = take ? m[2 * i] : m[2 * i + 1];
    free(m);
    if (gone.to > gone.from)
        sx_code_replace_bytes(W.editor, gone.from, gone.to, "");
    sug_drop(i);
    typed(W.editor, NULL);              /* saved as typing is */
    sug_go(W.cur_sug);
}

static void s_prev_clicked(SxWidget *w, void *d) { (void) w; (void) d; sug_go(W.cur_sug - 1); }
static void s_next_clicked(SxWidget *w, void *d) { (void) w; (void) d; sug_go(W.cur_sug + 1); }
static void s_take_clicked(SxWidget *w, void *d) { (void) w; (void) d; sug_decide(W.cur_sug, 1); }
static void s_no_clicked(SxWidget *w, void *d) { (void) w; (void) d; sug_decide(W.cur_sug, 0); }

static void edit_answer(int button, const char *text, void *d)
{
    int i = (int) (intptr_t) d;
    if (button != 1 || i < 0 || i >= W.n_sug)
        return;
    int nm;
    SxCodeMark *m = marks_now(&nm);
    if (2 * i + 1 < nm) {               /* its new text as edited, then taken */
        SxCodeMark nw = m[2 * i + 1];
        sx_code_replace_bytes(W.editor, nw.from, nw.to, text ? text : "");
    }
    free(m);
    sug_decide(i, 1);
}

static void s_edit_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    int nm, i = W.cur_sug;
    SxCodeMark *m = marks_now(&nm);
    char *t = sx_code_get(W.editor), *now = NULL;
    if (t && 2 * i + 1 < nm)
        now = strndup(t + m[2 * i + 1].from, m[2 * i + 1].to - m[2 * i + 1].from);
    free(t);
    free(m);
    static const char *const B[] = { N_("Cancel"), N_("Take it") };
    const char *b[2] = { _(B[0]), _(B[1]) };
    sx_ask_text(W.app, W.win, _("Edit, then take"), _("The new text:"), now ? now : "", -1, b, 2, edit_answer,
                (void *) (intptr_t) i);
    free(now);
}

static void all_answer(int button, void *d)
{
    int take = (int) (intptr_t) d;
    if (button != 1)
        return;
    while (W.n_sug)
        sug_decide(W.n_sug - 1, take);
}

static void sug_all(int take)
{
    if (!W.n_sug)
        return;
    if (W.sug_decided) {                /* deciding one by one already: no question */
        all_answer(1, (void *) (intptr_t) take);
        return;
    }
    char q[200];
    snprintf(q, sizeof q, take ? _("Take all %d changes?") : _("Decline all %d changes?"), W.n_sug);
    static const char *const B[] = { N_("Cancel"), N_("Yes") };
    const char *b[2] = { _(B[0]), _(B[1]) };
    sx_ask(W.app, W.win, take ? _("Take all") : _("No to all"), q, b, 2, all_answer, (void *) (intptr_t) take);
}

static void s_take_all_clicked(SxWidget *w, void *d) { (void) w; (void) d; sug_all(1); }
static void s_no_all_clicked(SxWidget *w, void *d) { (void) w; (void) d; sug_all(0); }

/* the change the cursor is in becomes the current one (looked at a few times a second) */
static void sug_tick(SxApp *app, void *d)
{
    (void) d;
    W.sug_timer = 0;
    if (!W.win)
        return;
    if (W.n_sug) {
        size_t a, b;
        sx_code_selection(W.editor, &a, &b);
        int nm;
        SxCodeMark *m = marks_now(&nm);
        for (int i = 0; 2 * i + 1 < nm; i++)
            if (a >= m[2 * i].from && a <= m[2 * i + 1].to && i != W.cur_sug) {
                W.cur_sug = i;
                sug_bar();
                break;
            }
        free(m);
    }
    W.sug_timer = sx_after(app, 400, sug_tick, NULL);
}

/* new changes for the open chapter (file places; from the talk): with those waiting, in order;
 * how many went in */
static int sug_add(Sug *s, int n)
{
    int added = 0;
    if (!*W.file || !n)
        return 0;
    char *ft = file_text();
    Sug *old;
    int k = sug_now(&old);
    Sug *all = calloc((size_t) (k + n), sizeof *all);
    if (!all || !ft) {
        free(all);
        free(ft);
        sug_free(old, k);
        return 0;
    }
    memcpy(all, old, sizeof *all * (size_t) k);
    for (int i = 0; i < n; i++) {           /* over one waiting: left out */
        int over = 0;
        for (int j = 0; j < k && !over; j++) {
            size_t a1 = all[j].at, a2 = a1 + strlen(all[j].old), b1 = s[i].at, b2 = b1 + strlen(s[i].old);
            over = b1 < a2 && a1 < b2 ? 1 : (b1 == b2 && b1 > a1 && b1 < a2);
        }
        if (over)
            continue;
        all[k].at = s[i].at;
        all[k].old = strdup(s[i].old);
        all[k].new_ = strdup(s[i].new_);
        snprintf(all[k].by, sizeof all[k].by, "%s", s[i].by);
        all[k].time = s[i].time;
        k++;
        added++;
    }
    size_t a, b;
    sx_code_selection(W.editor, &a, &b);
    size_t cur = to_file(a);
    lay_in(ft, all, k);
    sug_free(all, k);
    free(old);
    free(ft);
    sx_code_select_bytes(W.editor, cur, cur);
    W.uncommitted = 1;
    save();
    return added;
}

static void open_chapter(int row)
{
    WrProject *p = project();
    W.loading = 1;
    free(W.saved_text);
    W.saved_text = NULL;
    int gone = 0;
    if (!p || row < 0 || row >= p->n) {
        *W.file = 0;
        sx_code_set(W.editor, "");
        W.n_sug = 0;
        sug_bar();
    } else {
        snprintf(W.file, sizeof W.file, "%s", p->ch[row].file);
        W.saved_text = wr_chapter(p, W.file);
        gone = lay_in_saved(p, W.file, W.saved_text ? W.saved_text : "");   /* its changes waiting */
        sx_button_set_text(W.done, p->ch[row].done ? _("Back to draft") : _("Done"));
    }
    W.sug_decided = 0;
    sx_widget_disable(W.editor, !*W.file);
    W.loading = 0;
    memtab_chapter_changed();
    if (gone) {
        char m[200];
        snprintf(m, sizeof m, _("%d changes waiting weren't in the text any more (changed outside)"), gone);
        show_status(m);
    } else {
        show_status(NULL);
    }
    talk_chapter_changed();
}

static void fill_list(const char *select)
{
    WrProject *p = project();
    for (int i = 0; i < W.nlabels; i++)
        free(W.labels[i]);
    free(W.labels);
    W.labels = NULL;
    W.nlabels = 0;
    W.total = 0;
    int sel = -1;
    if (p) {
        W.labels = calloc((size_t) (p->n ? p->n : 1), sizeof *W.labels);
        int remembered = mem_any(p);    /* the memory's marks only once there's a note */
        for (int i = 0; W.labels && i < p->n; i++) {
            char *text = wr_chapter(p, p->ch[i].file), title[300], words[32];
            int n = wr_words(wr_body_of(text));
            W.total += n;
            wr_title_of(text, _("untitled"), title, sizeof title);
            commas(n, words, sizeof words);
            int ms = remembered ? mem_state(p, p->ch[i].file, text ? text : "") : MEM_OK;
            if (asprintf(&W.labels[i], _("%d. %s%s · %s words · %s%s"), i + 1, p->ch[i].done ? "✓ " : "", title, words,
                         p->ch[i].done ? _("done") : _("draft"),
                         ms == MEM_NONE ? _(" · not in memory") : ms == MEM_OUTDATED ? _(" · memory outdated") : "") < 0)
                W.labels[i] = strdup("");
            free(text);
            if (select && !strcmp(select, p->ch[i].file))
                sel = i;
        }
        W.nlabels = p->n;
    }
    if (sel < 0 && p && p->n)
        sel = 0;
    sx_list_set_items(W.list, (const char *const *) W.labels, W.nlabels, sel);
    int has = p != NULL;
    sx_widget_disable(W.new_ch, !has);
    sx_widget_disable(W.del_ch, !has || !p->n);
    sx_widget_disable(W.up, !has || !p->n);
    sx_widget_disable(W.down, !has || !p->n);
    sx_widget_disable(W.done, !has || !p->n);
    sx_widget_disable(W.post_btn, !has || !p->n);
    open_chapter(sel);
}

/* the label of the open chapter, after typing has paused */
static void counted(SxApp *app, void *d)
{
    (void) app;
    (void) d;
    W.count_timer = 0;
    WrProject *p = project();
    int row = sx_list_get(W.list);
    if (!p || row < 0 || row >= W.nlabels || !*W.file)
        return;
    char *text = file_text(), title[300], words[32];
    wr_title_of(text ? text : "", _("untitled"), title, sizeof title);
    commas(wr_words(wr_body_of(text ? text : "")), words, sizeof words);
    free(W.labels[row]);
    if (asprintf(&W.labels[row], _("%d. %s%s · %s words · %s"), row + 1, p->ch[row].done ? "✓ " : "", title, words,
                 p->ch[row].done ? _("done") : _("draft")) < 0)
        W.labels[row] = strdup("");
    sx_list_set_items(W.list, (const char *const *) W.labels, W.nlabels, row);
    show_status(NULL);
    free(text);
}

static void save_due(SxApp *app, void *d)
{
    (void) app;
    (void) d;
    W.save_timer = 0;
    save();
}

/* Every keystroke: as little as possible. The save comes within a minute, the counts when you pause. */
static void typed(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (W.loading || !*W.file)
        return;
    if (!W.save_timer)
        W.save_timer = sx_after(W.app, SAVE_EVERY, save_due, NULL);
    if (W.count_timer)
        sx_after_cancel(W.app, W.count_timer);
    W.count_timer = sx_after(W.app, COUNT_AFTER, counted, NULL);
}

static void picked_chapter(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    int row = sx_list_get(W.list);
    WrProject *p = project();
    if (!p || row < 0 || row >= p->n || !strcmp(p->ch[row].file, W.file))
        return;
    leave(NULL);
    open_chapter(row);
}

static void new_chapter_answer(int button, const char *text, void *d)
{
    (void) d;
    WrProject *p = project();
    if (button != 1 || !p)
        return;
    char title[300], file[16];
    snprintf(title, sizeof title, "%s", text ? text : "");
    sx_trim(title);
    if (wr_add_chapter(p, *title ? title : _("Untitled"), "", *W.file ? W.file : NULL, file, sizeof file) == 0) {
        fill_list(file);
        sx_window_focus(W.win, W.editor);
    }
}

static void new_chapter(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    WrProject *p = project();
    if (!p)
        return;
    leave(NULL);
    char value[64];
    snprintf(value, sizeof value, _("Chapter %d"), p->n + 1);
    static const char *const B[] = { N_("Cancel"), N_("Add") };
    const char *b[2] = { _(B[0]), _(B[1]) };
    sx_ask_text(W.app, W.win, _("New chapter"), _("Title:"), value, -1, b, 2, new_chapter_answer, NULL);
}

static void delete_answer(int button, const char *text, int ticked, void *d)
{
    (void) text;
    (void) ticked;
    (void) d;
    WrProject *p = project();
    if (button != 1 || !p || !*W.file)
        return;
    save();
    char title[300], *now = file_text();
    wr_title_of(now ? now : "", W.file, title, sizeof title);
    free(now);
    int row = sx_list_get(W.list);
    wr_delete_chapter(p, W.file);
    char msg[400];
    snprintf(msg, sizeof msg, "Deleted %s", title);
    say_error(wr_commit(p, msg));
    *W.file = 0;
    W.uncommitted = 0;
    fill_list(row > 0 && row - 1 < p->n ? p->ch[row - 1].file : NULL);
}

static void delete_chapter(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (!*W.file)
        return;
    char *now = file_text(), title[300], text[500];
    wr_title_of(now ? now : "", W.file, title, sizeof title);
    free(now);
    snprintf(text, sizeof text, _("Delete \"%s\"?\n(It goes to the project's .trash folder.)"), title);
    static const char *const B[] = { N_("Cancel"), N_("Delete") };
    const char *b[2] = { _(B[0]), _(B[1]) };
    SxAskOpts o = { .danger = 1 };
    sx_ask_full(W.app, W.win, _("Delete"), text, b, 2, &o, delete_answer, NULL);
}

static void move(int step)
{
    WrProject *p = project();
    if (!p || !*W.file)
        return;
    save();
    char keep[16];
    snprintf(keep, sizeof keep, "%s", W.file);
    wr_move_chapter(p, keep, step);
    W.loading = 1;
    fill_list(keep);
    W.loading = 0;
}

static void up_clicked(SxWidget *w, void *d) { (void) w; (void) d; move(-1); }
static void down_clicked(SxWidget *w, void *d) { (void) w; (void) d; move(1); }

static void done_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    WrProject *p = project();
    if (!p || !*W.file)
        return;
    save();
    int done = 0;
    for (int i = 0; i < p->n; i++)
        if (!strcmp(p->ch[i].file, W.file))
            done = !p->ch[i].done;
    char keep[16];
    snprintf(keep, sizeof keep, "%s", W.file);
    wr_set_status(p, keep, done);
    fill_list(keep);
}

/* ---- projects ---- */
static void fill_projects(const char *select);

static void pick_project(int i)
{
    leave(NULL);
    W.cur = i;
    *W.file = 0;
    WrProject *p = project();
    if (p && strcmp(p->paragraphs, "lines")) {      /* a project from before: one line per paragraph */
        wr_to_lines(p);
        char m[400];
        snprintf(m, sizeof m, _("\"%s\" now has one line per paragraph (the empty lines between them are gone; "
                                "git has the version before)."), p->title);
        show_status(m);
    }
    talk_project_changed();
    fill_list(NULL);
    sx_window_relayout(W.win);
}

static void projects_changed(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    int i = sx_dropdown_get(W.projects);
    if (i != W.cur)
        pick_project(i);
}

static void fill_projects(const char *select)
{
    char keep[128] = "";
    if (select)
        snprintf(keep, sizeof keep, "%s", select);
    else if (project())
        snprintf(keep, sizeof keep, "%s", project()->id);
    leave(NULL);
    wr_free_all(W.pr, W.np);
    W.np = wr_load_all(&W.pr);
    const char **names = calloc((size_t) (W.np ? W.np : 1), sizeof *names);
    int sel = W.np ? 0 : -1;
    for (int i = 0; names && i < W.np; i++) {
        names[i] = W.pr[i].title;
        if (*keep && !strcmp(W.pr[i].id, keep))
            sel = i;
    }
    sx_dropdown_set_items(W.projects, names, W.np, sel);
    free(names);
    W.cur = -1;
    *W.file = 0;
    if (sel >= 0)
        pick_project(sel);
    else
        fill_list(NULL);
    sx_widget_disable(W.folder_btn, sel < 0);
}

static void new_project_answer(int button, const char *text, void *d)
{
    (void) d;
    char title[300];
    snprintf(title, sizeof title, "%s", text ? text : "");
    sx_trim(title);
    if (button != 1 || !*title)
        return;
    char id[128];
    char *t[] = { (char *) "Chapter 1" }, *b[] = { (char *) "" };
    if (wr_create(title, 1, t, b, 1, id, sizeof id) == 0)
        fill_projects(id);
}

static void rename_answer(int button, const char *text, void *d)
{
    (void) d;
    WrProject *p = project();
    char title[256];
    snprintf(title, sizeof title, "%s", text ? text : "");
    sx_trim(title);
    if (button != 1 || !p || !*title)
        return;
    snprintf(p->title, sizeof p->title, "%s", title);
    wr_write(p);
    fill_projects(p->id);
}

static void delete_project_answer(int button, const char *text, int ticked, void *d)
{
    (void) text;
    (void) ticked;
    (void) d;
    WrProject *p = project();
    if (button != 1 || !p)
        return;
    leave(NULL);
    char id[128], title[256], m[400];
    snprintf(id, sizeof id, "%s", p->id);
    snprintf(title, sizeof title, "%s", p->title);
    if (wr_trash(id) != 0) {
        show_status(_("It could not be moved."));
        return;
    }
    W.cur = -1;
    *W.file = 0;
    fill_projects(NULL);
    snprintf(m, sizeof m, _("Project \"%s\" moved to the trash."), title);
    show_status(m);
}

static void import_window(void);

/* ---- Export: the whole story as one file (export.c), where millerSX says ---- */
static struct {
    SysDialog *d;
    SxWidget *kind, *author, *only;
    int choosing, kind_v, only_v;
    char id[128];
} X;

static void export_gone(SysDialog *d, void *data)
{
    (void) d;
    (void) data;
    X.d = NULL;
}

static void export_chosen(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    (void) data;
    X.choosing = 0;
    WrProject *p = project();
    if (code != 0 || !out || !p || strcmp(p->id, X.id))
        return;
    char path[1100], why[300], m[1500];
    snprintf(path, sizeof path, "%s", out);
    sx_trim(path);
    if (!*path)
        return;
    const char *end = EX_ENDS[X.kind_v];
    size_t l = strlen(path), e = strlen(end);
    if (l < e || strcasecmp(path + l - e, end))
        strncat(path, end, sizeof path - l - 1);
    int n = ex_export(p, X.kind_v, path, p->author, X.only_v, why, sizeof why);
    if (n < 0)
        snprintf(m, sizeof m, _("Could not write %s: %s"), path, why);
    else
        snprintf(m, sizeof m, _("Exported %d chapters to %s"), n, path);
    show_status(m);
}

static void export_go(SxWidget *w, void *data)
{
    (void) w;
    WrProject *p = project();
    if (!p || X.choosing)
        return;
    X.kind_v = sx_dropdown_get(X.kind);
    if (X.kind_v < 0 || X.kind_v >= EX_KINDS)
        X.kind_v = 0;
    X.only_v = sx_check_get(X.only);
    char author[256];
    snprintf(author, sizeof author, "%s", sx_entry_get(X.author));
    sx_trim(author);
    if (strcmp(author, p->author)) {    /* kept with the story */
        snprintf(p->author, sizeof p->author, "%s", author);
        wr_write(p);
    }
    int any = 0;
    for (int i = 0; i < p->n && !any; i++)
        any = !X.only_v || p->ch[i].done;
    if (!any) {
        sys_dialog_status(data, _("No chapter to export (none is marked done)."));
        return;
    }
    snprintf(X.id, sizeof X.id, "%s", p->id);
    sys_dialog_close(data);
    char name[400], dir[1100];
    snprintf(name, sizeof name, "%s%s", p->title, EX_ENDS[X.kind_v]);
    for (char *c = name; *c; c++)
        if (*c == '/')
            *c = '-';
    const char *home = getenv("HOME");
    struct stat st;
    snprintf(dir, sizeof dir, "%s/Documents", home ? home : "");
    if (stat(dir, &st) || !S_ISDIR(st.st_mode))
        snprintf(dir, sizeof dir, "%s", home ? home : "/");
    char *argv[] = { (char *) chooser_self(), "--choose", "save", name, dir, NULL };
    if (sx_run_async(W.app, argv, NULL, NULL, SX_RUN_QUIET, export_chosen, NULL) >= 0)
        X.choosing = 1;
}

static void export_cancel(SxWidget *w, void *data)
{
    (void) w;
    sys_dialog_close(data);
}

static void export_window(void)
{
    WrProject *p = project();
    if (!p)
        return;
    if (X.d) {
        sys_dialog_raise(X.d);
        return;
    }
    char title[400];
    snprintf(title, sizeof title, _("Export \"%s\""), p->title);
    X.d = sys_dialog_new(title, NULL, 520, 300, export_gone, NULL);
    if (!X.d)
        return;
    SysForm *f = sys_dialog_form(X.d);
    form_full_width(f);
    SxWindow *win = form_window(f);
    const char *kinds[EX_KINDS];
    char names[EX_KINDS][80];
    for (int i = 0; i < EX_KINDS; i++) {
        snprintf(names[i], sizeof names[i], "%s  (%s)", _(EX_NAMES[i]), EX_ENDS[i]);
        kinds[i] = names[i];
    }
    X.kind = sx_dropdown_new(win, kinds, EX_KINDS, X.kind_v);
    form_row(f, N_("Format"), X.kind);
    X.author = sx_entry_new(win, p->author, _("for the title page and the e-book"));
    form_row(f, N_("Author"), X.author);
    X.only = sx_check_new(win, _("Only chapters marked done"), X.only_v);
    form_wide(f, X.only);
    sys_dialog_button(X.d, N_("Cancel"), SX_BUTTON_NORMAL, export_cancel);
    sys_dialog_button(X.d, N_("Export…"), SX_BUTTON_ACCENT, export_go);
    sys_dialog_ready(X.d);
}

/* the open chapter, as the HTML a site like AO3 takes, to the clipboard (as HTML, and as its text
 * for an HTML box) */
static void post_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (!*W.file)
        return;
    save();
    char *text = file_text();
    char *html = ex_for_posting(wr_body_of(text ? text : ""));
    sx_clip_set_html(W.app, html, html);
    free(html);
    free(text);
    show_status(_("Copied for posting"));
}

static void menu_pick(SxMenu *m, int item, void *d)
{
    (void) m;
    (void) d;
    WrProject *p = project();
    if (item == 0) {
        static const char *const B[] = { N_("Cancel"), N_("Create") };
        const char *b[2] = { _(B[0]), _(B[1]) };
        sx_ask_text(W.app, W.win, _("New project"), _("Title:"), "", -1, b, 2, new_project_answer, NULL);
    } else if (item == 1) {
        leave(NULL);
        import_window();
    } else if (item == 2 && p) {
        leave(NULL);
        export_window();
    } else if (item == 3 && p) {
        static const char *const B[] = { N_("Cancel"), N_("Rename") };
        const char *b[2] = { _(B[0]), _(B[1]) };
        sx_ask_text(W.app, W.win, _("Rename"), _("Title:"), p->title, -1, b, 2, rename_answer, NULL);
    } else if (item == 4 && p) {
        char text[700], dir[1100];
        wr_dir(dir, sizeof dir);
        snprintf(text, sizeof text, _("Delete the project \"%s\" with all its %d chapters?\n(It goes to %s/.trash, from "
                                      "where it can be got back.)"), p->title, p->n, dir);
        static const char *const B[] = { N_("Cancel"), N_("Delete") };
        const char *b[2] = { _(B[0]), _(B[1]) };
        SxAskOpts o = { .danger = 1 };
        sx_ask_full(W.app, W.win, _("Delete project"), text, b, 2, &o, delete_project_answer, NULL);
    } else if (item == 5 && p) {     /* Keep versions (git) */
        p->git = !p->git;
        wr_write(p);
        if (p->git)
            say_error(wr_commit(p, "Versions on"));
        show_status(p->git ? _("Versions kept: a commit each time you leave a chapter you changed")
                           : _("Versions not kept"));
    }
}

static void menu_free(SxMenu *m, void *d)
{
    (void) d;
    sx_menu_free(m);
}

static void menu_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    WrProject *p = project();
    SxMenu *m = sx_menu_new(W.app);
    sx_menu_add(m, _("New project…"), menu_pick, NULL);
    sx_menu_add(m, _("Import…"), menu_pick, NULL);
    sx_menu_add(m, _("Export…"), menu_pick, NULL);
    sx_menu_add(m, _("Rename…"), menu_pick, NULL);
    sx_menu_add(m, _("Delete project…"), menu_pick, NULL);
    sx_menu_add(m, p && p->git ? _("✓ Keep versions (git)") : _("Keep versions (git)"), menu_pick, NULL);
    if (!p) {
        sx_menu_disable(m, 2);
        sx_menu_disable(m, 3);
        sx_menu_disable(m, 4);
        sx_menu_disable(m, 5);
    }
    sx_menu_on_done(m, menu_free, NULL);
    sx_menu_popup_at_pointer(m, 1);
}

static void folder_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    WrProject *p = project();
    if (!p)
        return;
    char dir[1200];
    wr_folder(p->id, dir, sizeof dir);
    char *argv[] = { "xdg-open", dir, NULL };   /* the desktop\'s file manager */
    sx_spawn(argv, NULL);
}

/* ---- Import: pasted text or a file, split into chapters ---- */
static struct {
    SxWindow *win;
    SxWidget *text, *file_btn, *how, *start, *found, *summary, *new_radio, *name, *here_radio, *ok, *cancel;
    char **titles, **bodies, **labels;
    int *chapter, *ticked, n, later, choosing;
} I;

static void import_count(void)
{
    int n = 0, words = 0;
    for (int i = 0; i < I.n; i++)
        if (I.ticked[i]) {
            n++;
            words += wr_words(I.bodies[i]);
        }
    char w[32], line[200];
    commas(words, w, sizeof w);
    snprintf(line, sizeof line, _("%d chapters, %s words"), n, w);
    sx_label_set(I.summary, line);
}

static void import_labels(int keep)
{
    for (int i = 0; I.labels && i < I.n; i++)
        free(I.labels[i]);
    free(I.labels);
    I.labels = calloc((size_t) (I.n ? I.n : 1), sizeof *I.labels);
    for (int i = 0; I.labels && i < I.n; i++) {
        char w[32];
        commas(wr_words(I.bodies[i]), w, sizeof w);
        if (asprintf(&I.labels[i], "%s  %s  ·  %s words", I.ticked[i] ? "☑" : "☐", I.titles[i], w) < 0)
            I.labels[i] = strdup("");
    }
    sx_list_set_items(I.found, (const char *const *) I.labels, I.n, keep);
    import_count();
}

static void resplit(void)
{
    if (I.n) {
        wr_pieces_free(I.n, I.titles, I.bodies, I.chapter);
        free(I.ticked);
    }
    I.n = 0;
    I.titles = I.bodies = NULL;
    I.chapter = I.ticked = NULL;
    int how = sx_dropdown_get(I.how);
    sx_widget_show(I.start, how == 2);
    char *text = sx_code_get(I.text);
    const char *t = text ? text : "";
    int empty = 1;
    for (const char *c = t; *c && empty; c++)
        empty = *c == ' ' || *c == '\n' || *c == '\t' || *c == '\r';
    if (!empty) {
        I.n = wr_split(t, how < 0 ? 0 : how, sx_entry_get(I.start), &I.titles, &I.bodies, &I.chapter);
        I.ticked = calloc((size_t) (I.n ? I.n : 1), sizeof *I.ticked);
        for (int i = 0; I.ticked && i < I.n; i++)
            I.ticked[i] = I.chapter[i];
    }
    free(text);
    import_labels(-1);
    sx_window_relayout(I.win);
}

static void later_due(SxApp *app, void *d)
{
    (void) app;
    (void) d;
    I.later = 0;
    resplit();
}

static void import_typed(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (I.later)
        sx_after_cancel(W.app, I.later);
    I.later = sx_after(W.app, 400, later_due, NULL);
}

static void how_changed(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    resplit();
}

/* a click on a found piece: ticked or not */
static void found_picked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    int row = sx_list_get(I.found);
    if (row < 0 || row >= I.n)
        return;
    I.ticked[row] = !I.ticked[row];
    import_labels(row);
}

static void file_chosen(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    (void) data;
    I.choosing = 0;
    if (!I.win || code != 0 || !out)
        return;
    char path[1100], why[400];
    snprintf(path, sizeof path, "%s", out);
    sx_trim(path);
    if (!*path)
        return;
    char *text = wr_read_file(path, why, sizeof why);
    if (!text) {
        char m[1600];
        snprintf(m, sizeof m, _("Can't read %s: %s"), path, why);
        sx_label_set(I.summary, m);
        return;
    }
    sx_code_set(I.text, text);
    free(text);
    if (!*sx_entry_get(I.name)) {       /* its name, without the ending, _ as spaces */
        const char *b = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
        char name[300];
        snprintf(name, sizeof name, "%.299s", b);
        char *dot = strrchr(name, '.');
        if (dot && dot != name)
            *dot = 0;
        for (char *c = name; *c; c++)
            if (*c == '_')
                *c = ' ';
        sx_entry_set(I.name, name);
    }
    resplit();
    size_t l = strlen(path);
    if (l > 4 && !strcasecmp(path + l - 4, ".pdf"))
        sx_label_set(I.summary, _("From a PDF: check the paragraphs; HTML keeps them (and the italics) better."));
}

static void from_file(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (I.choosing)
        return;
    const char *home = getenv("HOME");
    char *argv[] = { (char *) chooser_self(), "--choose", "file", (char *) (home ? home : "/"), NULL };
    if (sx_run_async(W.app, argv, NULL, NULL, SX_RUN_QUIET, file_chosen, NULL) >= 0)
        I.choosing = 1;
}

static void import_ok(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    int n = 0;
    for (int i = 0; i < I.n; i++)
        n += I.ticked[i];
    char name[300];
    snprintf(name, sizeof name, "%s", sx_entry_get(I.name));
    sx_trim(name);
    if (!n) {
        sx_label_set(I.summary, _("Nothing to import: no chapter is ticked."));
        return;
    }
    int new_project = sx_check_get(I.new_radio) || !project();
    if (new_project && !*name) {
        sx_label_set(I.summary, _("The new project needs a name."));
        return;
    }
    char **t = calloc((size_t) n, sizeof *t), **b = calloc((size_t) n, sizeof *b);
    int k = 0, words = 0;
    for (int i = 0; t && b && i < I.n; i++)
        if (I.ticked[i]) {
            t[k] = I.titles[i];
            b[k] = I.bodies[i];
            words += wr_words(I.bodies[i]);
            k++;
        }
    char select[128] = "";
    if (new_project) {
        wr_create(name, k, t, b, 1, select, sizeof select);
    } else {
        WrProject *p = project();
        /* Into a project that has nothing written yet (the empty "Chapter 1" of New project…): the
         * imported chapters take the place of the empty ones. */
        int empty = 1;
        for (int i = 0; i < p->n && empty; i++) {
            char *text = wr_chapter(p, p->ch[i].file);
            empty = !wr_words(wr_body_of(text));
            free(text);
        }
        if (empty) {
            *W.file = 0;
            while (p->n)
                wr_delete_chapter(p, p->ch[0].file);
        }
        for (int i = 0; i < k; i++)
            wr_add_chapter(p, t[i], b[i], NULL, NULL, 0);
        char msg[100];
        snprintf(msg, sizeof msg, "Imported %d chapters", k);
        say_error(wr_commit(p, msg));
        snprintf(select, sizeof select, "%s", p->id);
    }
    free(t);
    free(b);
    char wds[32], m[200];
    commas(words, wds, sizeof wds);
    snprintf(m, sizeof m, _("Imported %d chapters, %s words."), k, wds);
    sx_window_close(I.win);
    fill_projects(select);
    show_status(m);
}

static void import_cancel(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    sx_window_close(I.win);
}

static void import_layout(SxWindow *w, void *d)
{
    (void) d;
    if (!I.cancel)
        return;
    int p = pad(), ch = sx_control_height(W.app), bw, bh, x = p, y = p;
    sx_widget_size(I.file_btn, &bw, &bh);
    sx_widget_place(I.file_btn, x, y, bw, ch);
    x += bw + 3 * p;
    sx_widget_place(I.how, x, y, sx_px(W.app, 240), ch);
    x += sx_px(W.app, 240) + p;
    sx_widget_place(I.start, x, y, sx_px(W.app, 180), ch);
    y += ch + p;
    int bottom = w->h - p - ch, into = bottom - p - ch, sum_h = sx_font_height(W.app->font) + p;
    int lw = (w->w - 3 * p) * 2 / 3, rw = w->w - 3 * p - lw;
    sx_widget_place(I.text, p, y, lw, into - p - y);
    sx_widget_place(I.found, 2 * p + lw, y, rw, into - p - y - sum_h);
    sx_widget_place(I.summary, 2 * p + lw, into - p - sum_h + p / 2, rw, sum_h - p);
    int rx = p, rbw, rbh;
    sx_widget_size(I.new_radio, &rbw, &rbh);
    sx_widget_place(I.new_radio, rx, into, rbw, ch);
    rx += rbw + p;
    sx_widget_place(I.name, rx, into, sx_px(W.app, 300), ch);
    rx += sx_px(W.app, 300) + 3 * p;
    sx_widget_size(I.here_radio, &rbw, &rbh);
    sx_widget_place(I.here_radio, rx, into, w->w - p - rx, ch);
    int okw = sx_px(W.app, 100);
    sx_widget_place(I.ok, w->w - p - okw, bottom, okw, ch);
    sx_widget_place(I.cancel, w->w - 2 * p - 2 * okw, bottom, okw, ch);
}

static void import_paint(SxWindow *w, SxCanvas *c, void *d)
{
    (void) d;
    sx_fill(c, &w->app->theme.bg, 0, 0, w->w, w->h);
}

static void import_gone(SxWindow *w, void *d)
{
    (void) w;
    (void) d;
    if (I.later)
        sx_after_cancel(W.app, I.later);
    if (I.n) {
        wr_pieces_free(I.n, I.titles, I.bodies, I.chapter);
        free(I.ticked);
    }
    for (int i = 0; I.labels && i < I.n; i++)
        free(I.labels[i]);
    free(I.labels);
    memset(&I, 0, sizeof I);
}

static int import_key(SxWindow *w, KeySym ks, unsigned state, void *d)
{
    (void) state;
    (void) d;
    if (ks == XK_Escape) {
        sx_window_close(w);
        return 1;
    }
    return 0;
}

static void import_window(void)
{
    if (I.win) {
        sx_window_present(I.win);
        return;
    }
    memset(&I, 0, sizeof I);
    I.win = sx_window_new_named(W.app, "import", _("Import"), 980, 720, 600, 400, import_paint, import_layout, NULL);
    I.win->on_destroy = import_gone;
    I.win->on_key = import_key;
    I.file_btn = sx_button_new(I.win, _("From file…"), SX_BUTTON_NORMAL);
    sx_widget_on_change(I.file_btn, from_file, NULL);
    const char *splits[4];
    for (int i = 0; i < 4; i++)
        splits[i] = _(WR_SPLITS[i]);
    I.how = sx_dropdown_new(I.win, splits, 4, 0);
    sx_widget_on_change(I.how, how_changed, NULL);
    I.start = sx_entry_new(I.win, "", _("e.g. Chapter"));
    sx_entry_live(I.start, 1);
    sx_widget_on_change(I.start, import_typed, NULL);
    I.text = sx_code_new(I.win);
    sx_code_lang(I.text, "text.md");
    sx_code_wrap(I.text, 1);
    sx_widget_on_change(I.text, import_typed, NULL);
    static const char *const NONE[] = { "" };
    I.found = sx_list_new(I.win, NONE, 0, -1);
    sx_widget_on_change(I.found, found_picked, NULL);
    I.summary = sx_label_new(I.win, _("Paste the text on the left (from a web page the italics come along), or take a "
                                      "file: HTML (an AO3 download, a saved page), PDF, Markdown or plain text."), SX_LABEL_DIM);
    WrProject *p = project();
    I.new_radio = sx_radio_new(I.win, _("New project:"), 1, p == NULL);
    I.name = sx_entry_new(I.win, "", "");
    char here[400];
    if (p)
        snprintf(here, sizeof here, _("Add to \"%s\" after its last chapter"), p->title);
    else
        snprintf(here, sizeof here, "%s", _("Add to the current project"));
    I.here_radio = sx_radio_new(I.win, here, 1, p != NULL);
    sx_widget_disable(I.here_radio, p == NULL);
    I.ok = sx_button_new(I.win, _("Import"), SX_BUTTON_ACCENT);
    sx_widget_on_change(I.ok, import_ok, NULL);
    I.cancel = sx_button_new(I.win, _("Cancel"), SX_BUTTON_NORMAL);
    sx_widget_on_change(I.cancel, import_cancel, NULL);
    resplit();
    sx_window_relayout(I.win);
    sx_window_focus(I.win, I.text);
}

/* ---- the window ---- */
static void layout(SxWindow *w, void *d)
{
    (void) d;
    if (!W.status || !W.talk_btn)       /* not all made yet */
        return;
    int p = pad(), ch = sx_control_height(W.app), bw, bh, x = p, y = p;
    sx_widget_place(W.projects, x, y, sx_px(W.app, 320), ch);
    x += sx_px(W.app, 320) + p;
    sx_widget_size(W.menu_btn, &bw, &bh);
    sx_widget_place(W.menu_btn, x, y, bw, ch);
    x += bw + p;
    sx_widget_size(W.folder_btn, &bw, &bh);
    sx_widget_place(W.folder_btn, x, y, bw, ch);
    x += bw + p;
    sx_widget_size(W.post_btn, &bw, &bh);
    sx_widget_place(W.post_btn, x, y, bw, ch);
    sx_widget_size(W.talk_btn, &bw, &bh);
    sx_widget_place(W.talk_btn, w->w - p - bw, y, bw, ch);
    y += ch + p;
    int sh = sx_font_height(W.app->font_small) + p, lw = sx_px(W.app, 300);
    int body = w->h - y - p - sh;
    /* left: the chapters, their buttons under them */
    SxWidget *btns[] = { W.new_ch, W.del_ch, W.up, W.down, W.done };
    int rows_h = 2 * ch + p;
    sx_widget_place(W.list, p, y, lw, body - rows_h - p);
    int by = y + body - rows_h, bx = p, half = (lw - p) / 2;
    sx_widget_place(btns[0], bx, by, half, ch);
    sx_widget_place(btns[1], bx + half + p, by, lw - half - p, ch);
    int third = (lw - 2 * p) / 3;
    sx_widget_place(btns[2], bx, by + ch + p, third, ch);
    sx_widget_place(btns[3], bx + third + p, by + ch + p, third, ch);
    sx_widget_place(btns[4], bx + 2 * (third + p), by + ch + p, lw - 2 * (third + p), ch);
    /* middle: the chapter; right: the talk, when it's shown */
    int tw = talk_shown() ? (w->w * 32 / 100 > sx_px(W.app, 360) ? w->w * 32 / 100 : sx_px(W.app, 360)) : 0;
    int ew = w->w - 3 * p - lw - (tw ? tw + p : 0), ex = 2 * p + lw, ey = y, eh = body;
    if (W.s_lbl && W.s_lbl->visible) {  /* changes waiting: what this one is, its buttons (in rows) */
        int lh2 = sx_font_height(W.app->font_small) + p / 2;
        sx_widget_place(W.s_lbl, ex, ey, ew, lh2);
        int by2 = ey + lh2, bx = ex;
        SxWidget *btn[] = { W.s_prev, W.s_next, W.s_take, W.s_no, W.s_edit, W.s_take_all, W.s_no_all };
        for (int i = 0; i < 7; i++) {
            sx_widget_size(btn[i], &bw, &bh);
            if (bx > ex && bx + bw > ex + ew) {    /* no room left in this row */
                bx = ex;
                by2 += ch + p / 2;
            }
            sx_widget_place(btn[i], bx, by2, bw, ch);
            bx += bw + p / 2;
        }
        int used = by2 + ch + p / 2 - ey;
        ey += used;
        eh -= used;
    }
    sx_widget_place(W.editor, ex, ey, ew, eh);
    if (tw) {                           /* Talk | Memory over the panel */
        int tbw, tbh;
        sx_widget_size(W.rtabs, &tbw, &tbh);
        sx_widget_place(W.rtabs, w->w - p - tw, y, tw, tbh);
        talk_place(w->w - p - tw, y + tbh + p / 2, tw, body - tbh - p / 2);
        memtab_place(w->w - p - tw, y + tbh + p / 2, tw, body - tbh - p / 2);
    }
    sx_widget_place(W.status, p, w->h - p - sh + p / 2, w->w - 2 * p, sh - p);
}

static void paint(SxWindow *w, SxCanvas *c, void *d)
{
    (void) d;
    sx_fill(c, &w->app->theme.bg, 0, 0, w->w, w->h);
}

static int on_key(SxWindow *w, KeySym ks, unsigned state, void *d)
{
    (void) w;
    (void) d;
    if ((state & ControlMask) && (ks == XK_s || ks == XK_S)) {
        leave(_("Saved"));
        return 1;
    }
    return talk_key(ks, state);
}

static void closing(SxWindow *w, void *d)
{
    (void) d;
    leave(NULL);                    /* what was typed, kept and committed */
    talk_close();
    memtab_close();
    if (I.win)
        sx_window_close(I.win);
    sx_window_close(w);
}

static void destroyed(SxWindow *w, void *d)
{
    (void) w;
    (void) d;
    if (W.save_timer)
        sx_after_cancel(W.app, W.save_timer);
    if (W.count_timer)
        sx_after_cancel(W.app, W.count_timer);
    if (W.sug_timer)
        sx_after_cancel(W.app, W.sug_timer);
    free(W.smeta);
    wr_free_all(W.pr, W.np);
    for (int i = 0; i < W.nlabels; i++)
        free(W.labels[i]);
    free(W.labels);
    free(W.saved_text);
    SxApp *app = W.app;
    memset(&W, 0, sizeof W);
    W.app = app;
    W.cur = -1;
}

void writing_window_close(void)
{
    if (W.win) {
        leave(NULL);
        sx_window_close(W.win);
    }
}

static WrProject *host_project(void)
{
    return project();
}

static const char *host_file(void)
{
    return W.file;
}

/* the right panel as chosen: hidden, Talk or Memory */
static void apply_panel(void)
{
    int on = talk_shown();
    sx_widget_show(W.rtabs, on);
    talk_widgets(on && W.rtab == 0);
    memtab_show(on && W.rtab == 1);
    sx_window_relayout(W.win);
}

static void rtabs_changed(SxWidget *w, void *d)
{
    (void) d;
    W.rtab = sx_tabs_get(w);
    apply_panel();
}

/* the chapter list's labels again (the memory's marks), the editor left as it is */
static void relabel(void)
{
    WrProject *p = project();
    if (!p)
        return;
    int sel = sx_list_get(W.list);
    for (int i = 0; i < W.nlabels; i++)
        free(W.labels[i]);
    free(W.labels);
    W.labels = calloc((size_t) (p->n ? p->n : 1), sizeof *W.labels);
    W.nlabels = 0;
    int remembered = mem_any(p);
    for (int i = 0; W.labels && i < p->n; i++) {
        char *text = wr_chapter(p, p->ch[i].file), title[300], words[32];
        commas(wr_words(wr_body_of(text)), words, sizeof words);
        wr_title_of(text, _("untitled"), title, sizeof title);
        int ms = remembered ? mem_state(p, p->ch[i].file, text ? text : "") : MEM_OK;
        if (asprintf(&W.labels[i], _("%d. %s%s · %s words · %s%s"), i + 1, p->ch[i].done ? "✓ " : "", title, words,
                     p->ch[i].done ? _("done") : _("draft"),
                     ms == MEM_NONE ? _(" · not in memory") : ms == MEM_OUTDATED ? _(" · memory outdated") : "") < 0)
            W.labels[i] = strdup("");
        free(text);
        W.nlabels++;
    }
    sx_list_set_items(W.list, (const char *const *) W.labels, W.nlabels, sel);
}

static void talk_clicked(SxWidget *w, void *d)
{
    (void) d;
    talk_show(!talk_shown());
    apply_panel();
    sx_button_set_text(w, talk_shown() ? _("Hide talk") : _("Talk"));
    sx_window_relayout(W.win);
}

void writing_window(SxApp *app);

void writing_window(SxApp *app)
{
    if (W.win) {
        sx_window_present(W.win);
        return;
    }
    memset(&W, 0, sizeof W);
    W.app = app;
    W.cur = -1;
    /* as big as slynxsys opens: 70 % of the screen's width, 60 % of its height */
    int k = sx_px(app, 1000), ww = DisplayWidth(app->dpy, app->screen) * 70 / 100 * 1000 / k,
        wh = DisplayHeight(app->dpy, app->screen) * 60 / 100 * 1000 / k;
    W.win = sx_window_new_named(app, "writing", _("Writing"), ww > 900 ? ww : 900, wh > 520 ? wh : 520, 700, 420, paint, layout, NULL);
    W.win->on_key = on_key;
    W.win->on_close = closing;
    W.win->on_destroy = destroyed;
    static const char *const NONE[] = { "" };
    W.projects = sx_dropdown_new(W.win, NONE, 0, -1);
    sx_widget_on_change(W.projects, projects_changed, NULL);
    W.menu_btn = sx_button_new(W.win, _("Project"), SX_BUTTON_NORMAL);
    sx_widget_on_change(W.menu_btn, menu_clicked, NULL);
    W.folder_btn = sx_button_new(W.win, _("Folder"), SX_BUTTON_NORMAL);
    sx_widget_on_change(W.folder_btn, folder_clicked, NULL);
    W.post_btn = sx_button_new(W.win, _("Copy for AO3"), SX_BUTTON_NORMAL);
    sx_widget_on_change(W.post_btn, post_clicked, NULL);
    W.list = sx_list_new(W.win, NONE, 0, -1);
    sx_widget_on_change(W.list, picked_chapter, NULL);
    W.new_ch = sx_button_new(W.win, _("New chapter"), SX_BUTTON_NORMAL);
    sx_widget_on_change(W.new_ch, new_chapter, NULL);
    W.del_ch = sx_button_new(W.win, _("Delete"), SX_BUTTON_NORMAL);
    sx_widget_on_change(W.del_ch, delete_chapter, NULL);
    W.up = sx_button_new(W.win, "↑", SX_BUTTON_NORMAL);
    sx_widget_on_change(W.up, up_clicked, NULL);
    W.down = sx_button_new(W.win, "↓", SX_BUTTON_NORMAL);
    sx_widget_on_change(W.down, down_clicked, NULL);
    W.done = sx_button_new(W.win, _("Done"), SX_BUTTON_NORMAL);
    sx_widget_on_change(W.done, done_clicked, NULL);
    W.editor = sx_code_new(W.win);
    sx_code_lang(W.editor, "chapter.md");
    sx_code_wrap(W.editor, 1);
    sx_widget_on_change(W.editor, typed, NULL);
    W.status = sx_label_new(W.win, "", SX_LABEL_SMALL);
    W.s_lbl = sx_label_new(W.win, "", SX_LABEL_SMALL);
    struct { SxWidget **w; const char *text; int kind; void (*cb)(SxWidget *, void *); } SB[] = {
        { &W.s_prev, "◀", SX_BUTTON_NORMAL, s_prev_clicked }, { &W.s_next, "▶", SX_BUTTON_NORMAL, s_next_clicked },
        { &W.s_take, N_("Take"), SX_BUTTON_ACCENT, s_take_clicked }, { &W.s_no, N_("No"), SX_BUTTON_NORMAL, s_no_clicked },
        { &W.s_edit, N_("Edit…"), SX_BUTTON_NORMAL, s_edit_clicked },
        { &W.s_take_all, N_("Take all"), SX_BUTTON_NORMAL, s_take_all_clicked },
        { &W.s_no_all, N_("No to all"), SX_BUTTON_NORMAL, s_no_all_clicked } };
    for (int i = 0; i < 7; i++) {
        *SB[i].w = sx_button_new(W.win, _(SB[i].text), SB[i].kind);
        sx_widget_on_change(*SB[i].w, SB[i].cb, NULL);
    }
    sug_bar();
    W.sug_timer = sx_after(app, 400, sug_tick, NULL);
    static const TalkHost HOST = { host_project, host_file, save, show_status, NULL, file_text, to_file, sug_add };
    TalkHost h = HOST;
    h.editor = W.editor;
    talk_init(app, W.win, &h);
    static const MemHost MHOST = { host_project, host_file, file_text, save, show_status, relabel };
    memtab_init(app, W.win, &MHOST);
    const char *rt[2] = { _("Talk"), _("Memory") };
    W.rtabs = sx_tabs_new(W.win, rt, 2, 0);
    sx_widget_on_change(W.rtabs, rtabs_changed, NULL);
    W.talk_btn = sx_button_new(W.win, talk_shown() ? _("Hide talk") : _("Talk"), SX_BUTTON_NORMAL);
    sx_widget_on_change(W.talk_btn, talk_clicked, NULL);
    fill_projects(NULL);
    apply_panel();                      /* Talk or Memory, as chosen */
    sx_window_relayout(W.win);
}
