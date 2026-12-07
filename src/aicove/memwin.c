/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The Memory tab (next to Talk in the Writing window): the open chapter's note, as the archivist
 * wrote it or as you edited it, with how fresh it is; Read again, Save (what you change is locked),
 * Unlock; Read all (every chapter without an up-to-date note, cast and threads with them); the
 * story pages (style, cast, threads, plans) in a window of their own. memory.c does the work. */
#define _GNU_SOURCE
#include "memwin.h"
#include "memory.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    SxApp *app;
    SxWindow *win;
    MemHost h;
    int shown;
    SxWidget *fresh, *note, *again, *save, *unlock, *all, *pages, *stop, *progress;
    char note_for[64];                  /* the chapter the note shown is of */
    /* the story pages window */
    SxWindow *pw;
    SxWidget *p_which, *p_text, *p_save, *p_unlock, *p_remake, *p_note;
    int p_page;
} M;

/* ---- the open chapter's note ---- */
static void show_fresh(void)
{
    WrProject *p = M.h.project();
    const char *file = M.h.file();
    if (!p || !*file) {
        sx_label_set(M.fresh, "");
        return;
    }
    char *text = M.h.text();
    int st = mem_state(p, file, text ? text : "");
    free(text);
    static const char *const SAY[] = { N_("Not in memory yet: Read this chapter makes its note."),
                                       N_("Written for this text."),
                                       N_("The chapter changed since: Read again brings it up to date."),
                                       N_("Edited by you: kept as it is (Unlock lets it be read again).") };
    sx_label_set(M.fresh, _(SAY[st]));
    sx_button_set_text(M.again, st == MEM_NONE ? _("Read this chapter") : _("Read again"));
    sx_widget_disable(M.unlock, st != MEM_LOCKED);
}

void memtab_chapter_changed(void)
{
    if (!M.win)
        return;
    WrProject *p = M.h.project();
    const char *file = M.h.file();
    snprintf(M.note_for, sizeof M.note_for, "%s", file);
    char *note = NULL;
    if (p && *file) {
        char name[64];
        snprintf(name, sizeof name, "chapters/%s", file);
        note = mem_read(p, name);
    }
    sx_code_set(M.note, note ? note : "");
    sx_code_saved(M.note);
    free(note);
    sx_widget_disable(M.note, !p || !*file);
    show_fresh();
}

static void save_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    WrProject *p = M.h.project();
    if (!p || !*M.note_for)
        return;
    char name[80], *t = sx_code_get(M.note);
    snprintf(name, sizeof name, "chapters/%s", M.note_for);
    mem_save_by_user(p, name, t ? t : "");
    free(t);
    sx_code_saved(M.note);
    show_fresh();
    M.h.relabel();
    M.h.status(_("Note saved"));
}

static void unlock_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    WrProject *p = M.h.project();
    if (!p || !*M.note_for)
        return;
    char name[80];
    snprintf(name, sizeof name, "chapters/%s", M.note_for);
    mem_unlock(p, name);
    show_fresh();
    M.h.relabel();
}

/* ---- reading ---- */
static void busy(int on)
{
    sx_widget_show(M.stop, on && M.shown);
    sx_widget_disable(M.again, on);
    sx_widget_disable(M.all, on);
    if (M.p_remake)
        sx_widget_disable(M.p_remake, on);
    if (!on)
        sx_label_set(M.progress, "");
    sx_window_relayout(M.win);
}

static void on_progress(const char *t, void *d)
{
    (void) d;
    if (M.win)
        sx_label_set(M.progress, t);
}

static void pages_fill(void);

static void on_noted(const char *file, void *d)
{
    (void) d;
    if (!M.win)
        return;
    if (!strcmp(file, M.note_for) && !sx_code_modified(M.note))
        memtab_chapter_changed();
    M.h.relabel();
}

static void on_done(const char *error, void *d)
{
    (void) d;
    if (!M.win)
        return;
    busy(0);
    char line[400];
    if (error)
        snprintf(line, sizeof line, _("Memory: %s"), error);
    else
        snprintf(line, sizeof line, "%s", _("Memory up to date"));
    M.h.status(line);
    memtab_chapter_changed();
    if (M.pw)
        pages_fill();
    M.h.relabel();
}

static void build(char *const *files, int n, int pages, int again)
{
    WrProject *p = M.h.project();
    if (!p || mem_busy())
        return;
    M.h.save();
    static const MemCalls CALLS = { on_progress, on_noted, on_done, NULL };
    if (mem_build(M.app, p, files, n, pages, again, &CALLS) == 0)
        busy(1);
}

static void again_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (!*M.note_for)
        return;
    char *f[1] = { M.note_for };
    build(f, 1, 1, 1);
}

static void all_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    WrProject *p = M.h.project();
    if (!p || !p->n)
        return;
    char **f = calloc((size_t) p->n, sizeof *f);
    for (int i = 0; f && i < p->n; i++)
        f[i] = p->ch[i].file;
    build(f, f ? p->n : 0, 1, 0);
    free(f);
}

static void stop_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    mem_stop();
}

/* ---- the story pages: style and plans are yours; cast and threads made, what you edit locked ---- */
static void pages_fill(void)
{
    WrProject *p = M.h.project();
    if (!M.pw || !p)
        return;
    char *t = mem_read(p, MEM_PAGE_FILES[M.p_page]);
    sx_code_set(M.p_text, t);
    sx_code_saved(M.p_text);
    free(t);
    int made = M.p_page == 1 || M.p_page == 2;
    sx_widget_show(M.p_unlock, made);
    sx_widget_show(M.p_remake, made);
    static const char *const ABOUT[MEM_PAGES] = {
        N_("What the writing is going for: tone, readers, pace. Yours only; the models read it."),
        N_("The characters, made from the chapter notes. What you edit stays as you wrote it."),
        N_("Open and closed threads, made from the chapter notes. What you edit stays as you wrote it."),
        N_("Where the story is going, what must not be forgotten. Yours only; the models read it.") };
    sx_label_set(M.p_note, _(ABOUT[M.p_page]));
    sx_window_relayout(M.pw);
}

static void p_which_changed(SxWidget *w, void *d)
{
    (void) d;
    int i = sx_dropdown_get(w);
    if (i < 0 || i >= MEM_PAGES)
        return;
    M.p_page = i;
    pages_fill();
}

static void p_save_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    WrProject *p = M.h.project();
    if (!p)
        return;
    char *t = sx_code_get(M.p_text);
    mem_save_by_user(p, MEM_PAGE_FILES[M.p_page], t ? t : "");
    free(t);
    sx_code_saved(M.p_text);
    M.h.status(_("Saved"));
}

static void p_unlock_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    WrProject *p = M.h.project();
    if (p)
        mem_unlock(p, MEM_PAGE_FILES[M.p_page]);
    M.h.status(_("Unlocked: made again, your changes there may go"));
}

static void p_remake_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    build(NULL, 0, 2, 0);               /* cast and threads made again from all notes */
}

static void p_layout(SxWindow *w, void *d)
{
    (void) d;
    if (!M.p_note)
        return;
    SxApp *a = w->app;
    int p = sx_px(a, a->theme.padding > 0 ? a->theme.padding : 8), ch = sx_control_height(a), bw, bh, y = p;
    sx_widget_place(M.p_which, p, y, sx_px(a, 260), ch);
    y += ch + p / 2;
    int nh = 2 * (sx_font_height(a->font_small) + 4);
    sx_widget_place(M.p_note, p, y, w->w - 2 * p, nh);
    y += nh + p / 2;
    int by = w->h - p - ch, x = w->w - p;
    SxWidget *b[] = { M.p_save, M.p_unlock, M.p_remake };
    for (int i = 0; i < 3; i++) {
        if (!b[i]->visible)
            continue;
        sx_widget_size(b[i], &bw, &bh);
        x -= bw;
        sx_widget_place(b[i], x, by, bw, ch);
        x -= p;
    }
    sx_widget_place(M.p_text, p, y, w->w - 2 * p, by - p - y);
}

static void p_paint(SxWindow *w, SxCanvas *c, void *d)
{
    (void) d;
    sx_fill(c, &w->app->theme.bg, 0, 0, w->w, w->h);
}

static void p_destroyed(SxWindow *w, void *d)
{
    (void) w;
    (void) d;
    M.pw = NULL;
    M.p_which = M.p_text = M.p_save = M.p_unlock = M.p_remake = M.p_note = NULL;
}

static void pages_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    WrProject *p = M.h.project();
    if (!p)
        return;
    if (M.pw) {
        pages_fill();
        sx_window_present(M.pw);
        return;
    }
    char title[400];
    snprintf(title, sizeof title, _("Story pages: %s"), p->title);
    M.pw = sx_window_new_named(M.app, "memory", title, 760, 640, 420, 320, p_paint, p_layout, NULL);
    M.pw->on_destroy = p_destroyed;
    const char *names[MEM_PAGES];
    for (int i = 0; i < MEM_PAGES; i++)
        names[i] = _(MEM_PAGE_NAMES[i]);
    M.p_which = sx_dropdown_new(M.pw, names, MEM_PAGES, M.p_page);
    sx_widget_on_change(M.p_which, p_which_changed, NULL);
    M.p_note = sx_para_new(M.pw, "", SX_LABEL_DIM);
    M.p_text = sx_code_new(M.pw);
    sx_code_lang(M.p_text, "page.md");
    sx_code_wrap(M.p_text, 1);
    M.p_save = sx_button_new(M.pw, _("Save"), SX_BUTTON_ACCENT);
    sx_widget_on_change(M.p_save, p_save_clicked, NULL);
    M.p_unlock = sx_button_new(M.pw, _("Unlock"), SX_BUTTON_NORMAL);
    sx_widget_on_change(M.p_unlock, p_unlock_clicked, NULL);
    M.p_remake = sx_button_new(M.pw, _("Make again from the notes"), SX_BUTTON_NORMAL);
    sx_widget_on_change(M.p_remake, p_remake_clicked, NULL);
    sx_widget_disable(M.p_remake, mem_busy());
    pages_fill();
    sx_window_relayout(M.pw);
}

/* ---- the tab ---- */
void memtab_place(int x, int y, int w, int h)
{
    if (!M.win)
        return;
    SxApp *a = M.app;
    int p = sx_px(a, a->theme.padding > 0 ? a->theme.padding : 8), ch = sx_control_height(a), bw, bh;
    int lh = 2 * (sx_font_height(a->font_small) + 4), bottom = y + h;
    sx_widget_place(M.fresh, x, y, w, lh);
    y += lh + p / 2;
    /* the foot: Read all, Story pages…, Stop; the progress over them */
    int fy = bottom - ch;
    int bx = x;
    SxWidget *foot[] = { M.all, M.pages, M.stop };
    for (int i = 0; i < 3; i++) {
        if (!foot[i]->visible)
            continue;
        sx_widget_size(foot[i], &bw, &bh);
        sx_widget_place(foot[i], bx, fy, bw, ch);
        bx += bw + p / 2;
    }
    int ph = sx_font_height(a->font_small) + 4;
    fy -= ph + p / 2;
    sx_widget_place(M.progress, x, fy, w, ph);
    /* over it: the note's buttons */
    fy -= ch + p / 2;
    bx = x;
    SxWidget *row[] = { M.again, M.save, M.unlock };
    for (int i = 0; i < 3; i++) {
        sx_widget_size(row[i], &bw, &bh);
        sx_widget_place(row[i], bx, fy, bw, ch);
        bx += bw + p / 2;
    }
    sx_widget_place(M.note, x, y, w, fy - p / 2 - y > 40 ? fy - p / 2 - y : 40);
}

void memtab_show(int on)
{
    M.shown = on;
    SxWidget *all[] = { M.fresh, M.note, M.again, M.save, M.unlock, M.all, M.pages, M.progress };
    for (int i = 0; i < 8; i++)
        sx_widget_show(all[i], on);
    sx_widget_show(M.stop, on && mem_busy());
    if (on)
        memtab_chapter_changed();
}

void memtab_init(SxApp *app, SxWindow *win, const MemHost *host)
{
    memset(&M, 0, sizeof M);
    M.app = app;
    M.win = win;
    M.h = *host;
    M.fresh = sx_para_new(win, "", SX_LABEL_DIM);
    M.note = sx_code_new(win);
    sx_code_lang(M.note, "note.md");
    sx_code_wrap(M.note, 1);
    M.again = sx_button_new(win, _("Read again"), SX_BUTTON_NORMAL);
    sx_widget_on_change(M.again, again_clicked, NULL);
    M.save = sx_button_new(win, _("Save"), SX_BUTTON_ACCENT);
    sx_widget_on_change(M.save, save_clicked, NULL);
    M.unlock = sx_button_new(win, _("Unlock"), SX_BUTTON_NORMAL);
    sx_widget_on_change(M.unlock, unlock_clicked, NULL);
    M.all = sx_button_new(win, _("Read all"), SX_BUTTON_NORMAL);
    sx_widget_tip(M.all, _("A note for every chapter without an up-to-date one, the cast and threads with them"));
    sx_widget_on_change(M.all, all_clicked, NULL);
    M.pages = sx_button_new(win, _("Story pages…"), SX_BUTTON_NORMAL);
    sx_widget_on_change(M.pages, pages_clicked, NULL);
    M.stop = sx_button_new(win, _("Stop"), SX_BUTTON_NORMAL);
    sx_widget_on_change(M.stop, stop_clicked, NULL);
    M.progress = sx_label_new(win, "", SX_LABEL_SMALL);
    memtab_show(0);
}

void memtab_close(void)
{
    mem_stop();
    if (M.pw)
        sx_window_close(M.pw);
    memset(&M, 0, sizeof M);
}
