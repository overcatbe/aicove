/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A persona's knowledge, in a window of its own (the knowledge button): the files in its knowledge
 * folder with about how many tokens each, what that means for a chat, and
 *
 *   Add…          a file of this machine, through the file chooser; copied into the folder (the
 *                 original stays where it is), a name that's taken gets " (2)"
 *   dropped files the same
 *   🗑 on a row    the file into the trash
 *   Open folder   the folder in the file manager, for whoever wants it
 *
 * One window: the button again brings it to the front (for another persona, it shows that one's).
 * Only files knowledge can read are taken: text, Markdown, PDF, EPUB, Word, HTML … */
#define _GNU_SOURCE
#include "slynx.h"
#include "knowwin.h"
#include "knowledge.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static struct {
    SxApp *app;
    SxWindow *win;
    SxWidget *head, *list, *status, *add, *open, *close;
    Persona p;                      /* whose: its folder and name only (the list may change meanwhile) */
    char chooser[1024];             /* the program that picks a file (--choose file START) */
    KnowFile *f;
    int n, choosing;
    char (*text)[700];
    const char **rows;
} K;

static void say(const char *text)
{
    if (K.win)
        sx_label_set(K.status, text);
}

static void commas(long v, char *out, size_t n)
{
    char raw[32];
    snprintf(raw, sizeof raw, "%ld", v);
    size_t len = strlen(raw), o = 0;
    for (size_t i = 0; i < len && o + 2 < n; i++) {
        if (i && (len - i) % 3 == 0)
            out[o++] = ',';
        out[o++] = raw[i];
    }
    out[o] = 0;
}

static void fill(void)
{
    if (!K.win)
        return;
    free(K.f);
    free(K.text);
    free(K.rows);
    K.f = NULL;
    K.n = knowledge_files(&K.p, &K.f);
    K.text = calloc((size_t) (K.n ? K.n : 1), sizeof *K.text);
    K.rows = calloc((size_t) (K.n ? K.n : 1), sizeof *K.rows);
    long all = 0;
    for (int i = 0; i < K.n; i++) {
        char t[32];
        commas(K.f[i].tokens, t, sizeof t);
        /* TRANSLATORS: a knowledge file's row: its name, then about how many tokens it is */
        snprintf(K.text[i], sizeof K.text[0], _("%s\tabout %s tokens"), K.f[i].name, t);
        K.rows[i] = K.text[i];
        all += K.f[i].tokens;
    }
    sx_list_set_items(K.list, K.rows, K.n, -1);
    for (int i = 0; i < K.n; i++) {
        const char *icons[1] = { "edit-delete" }, *tips[1] = { _("Into the trash") };
        sx_list_row_actions(K.list, i, icons, tips, 1);
    }
    char h[600], num[32];
    commas(all, num, sizeof num);
    if (!K.n)
        snprintf(h, sizeof h, "%s", _("Nothing yet. Add… (or drop files here): text, Markdown, PDF, EPUB, Word, HTML."));
    else
        snprintf(h, sizeof h, ngettext("%d file, about %s tokens. Up to a quarter of the model's context goes into every "
                                       "chat as it is; more than that, and the persona looks things up in it.",
                                       "%d files, about %s tokens. Up to a quarter of the model's context goes into every "
                                       "chat as it is; more than that, and the persona looks things up in it.",
                                       (unsigned long) K.n),
                 K.n, num);
    sx_para_set(K.head, h);
    sx_window_relayout(K.win);
}

/* path copied into the knowledge folder; 1 done, else msg says why */
static int take(const char *path, char *msg, size_t mn)
{
    struct stat st;
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        snprintf(msg, mn, _("%s isn't a file."), base);
        return 0;
    }
    if (!knowledge_usable(base)) {
        snprintf(msg, mn, _("%s can't be read as knowledge (text, Markdown, PDF, EPUB, Word, HTML …)."), base);
        return 0;
    }
    char dir[1100], dest[1700];
    knowledge_dir(&K.p, dir, sizeof dir);
    if (sx_mkdirs(dir, 0755) != 0) {
        snprintf(msg, mn, _("Can't make %s"), dir);
        return 0;
    }
    snprintf(dest, sizeof dest, "%s/%s", dir, base);
    if (!strcmp(dest, path)) {
        snprintf(msg, mn, _("%s is in the knowledge already."), base);
        return 0;
    }
    const char *dot = strrchr(base, '.');
    int stem = dot && dot != base ? (int) (dot - base) : (int) strlen(base);
    for (int k = 2; access(dest, F_OK) == 0 && k < 1000; k++)      /* taken: "name (2).ext" */
        snprintf(dest, sizeof dest, "%s/%.*s (%d)%s", dir, stem, base, k, dot && dot != base ? dot : "");
    int in = open(path, O_RDONLY | O_CLOEXEC), out = -1, ok = in >= 0;
    if (ok)
        ok = (out = open(dest, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644)) >= 0;
    char buf[65536];
    ssize_t r;
    while (ok && (r = read(in, buf, sizeof buf)) != 0) {
        if (r < 0) {
            if (errno == EINTR)
                continue;
            ok = 0;
            break;
        }
        for (ssize_t w = 0, d; ok && w < r; w += d)
            if ((d = write(out, buf + w, (size_t) (r - w))) < 0)
                ok = 0;
    }
    if (in >= 0)
        close(in);
    if (out >= 0 && close(out) != 0)
        ok = 0;
    if (!ok) {
        if (out >= 0)
            unlink(dest);
        snprintf(msg, mn, _("%s couldn't be copied: %s"), base, strerror(errno));
        return 0;
    }
    snprintf(msg, mn, _("%s is in %s's knowledge now."), strrchr(dest, '/') + 1, K.p.name);
    return 1;
}

static void chosen(SxApp *app, int code, const char *out, void *data)
{
    (void) app; (void) data;
    K.choosing = 0;
    if (!K.win || code != 0 || !out || !*out)
        return;
    char path[4096], msg[700];
    snprintf(path, sizeof path, "%s", out);
    path[strcspn(path, "\n")] = 0;
    take(path, msg, sizeof msg);
    say(msg);
    fill();
}

static void on_add(SxWidget *w, void *d)
{
    (void) w; (void) d;
    if (K.choosing)
        return;
    const char *home = getenv("HOME");
    char start[1024];
    snprintf(start, sizeof start, "%s/Documents", home ? home : "");
    struct stat st;
    if (stat(start, &st) != 0 || !S_ISDIR(st.st_mode))
        snprintf(start, sizeof start, "%s", home ? home : "/");
    char *argv[] = { K.chooser, "--choose", "file", start, NULL };
    if (sx_run_async(K.app, argv, NULL, NULL, SX_RUN_QUIET, chosen, NULL) >= 0)
        K.choosing = 1;
    else
        say(_("The file chooser didn't start."));
}

static void dropped(SxWindow *w, char **paths, int n, void *data)
{
    (void) w; (void) data;
    char msg[700] = "";
    int took = 0;
    for (int i = 0; i < n; i++)
        took += take(paths[i], msg, sizeof msg);
    if (took > 1)
        snprintf(msg, sizeof msg, _("%d files are in %s's knowledge now."), took, K.p.name);
    say(msg);
    fill();
}

static void on_action(SxWidget *w, int row, int act, void *d)
{
    (void) w; (void) act; (void) d;
    if (row < 0 || row >= K.n)
        return;
    char dir[1100], path[1700], msg[700];
    knowledge_dir(&K.p, dir, sizeof dir);
    snprintf(path, sizeof path, "%s/%s", dir, K.f[row].name);
    if (sx_trash(path) == 0)
        snprintf(msg, sizeof msg, _("%s is in the trash."), K.f[row].name);
    else
        snprintf(msg, sizeof msg, _("%s couldn't go into the trash."), K.f[row].name);
    say(msg);
    fill();
}

static void on_open(SxWidget *w, void *d)
{
    (void) w; (void) d;
    char dir[1100];
    knowledge_dir(&K.p, dir, sizeof dir);
    sx_mkdirs(dir, 0755);
    char *argv[] = { "xdg-open", dir, NULL };
    sx_spawn(argv, NULL);
}

static void on_close(SxWidget *w, void *d)
{
    (void) w; (void) d;
    sx_window_close(K.win);
}

static void paint(SxWindow *w, SxCanvas *c, void *data)
{
    (void) data;
    sx_fill(c, &w->app->theme.bg, 0, 0, w->w, w->h);
}

static void layout(SxWindow *w, void *data)
{
    (void) data;
    SxApp *a = w->app;
    int pad = sx_px(a, a->theme.padding), ch = sx_control_height(a), bw, bh;
    int x = 2 * pad, right = w->w - 2 * pad, y = 2 * pad;
    sx_widget_place(K.head, x, y, right - x, ch);
    sx_widget_size(K.head, &bw, &bh);
    sx_widget_place(K.head, x, y, right - x, bh);
    y += bh + 2 * pad;
    int bottom = w->h - 2 * pad - ch;
    sx_widget_place(K.list, x, y, right - x, bottom - pad - y);
    sx_widget_size(K.close, &bw, &bh);
    int bx = right - bw;
    sx_widget_place(K.close, bx, bottom, bw, ch);
    sx_widget_size(K.open, &bw, &bh);
    bx -= pad + bw;
    sx_widget_place(K.open, bx, bottom, bw, ch);
    sx_widget_size(K.add, &bw, &bh);
    bx -= pad + bw;
    sx_widget_place(K.add, bx, bottom, bw, ch);
    sx_widget_place(K.status, x, bottom, bx - pad - x, ch);
}

static void gone(SxWindow *w, void *data)
{
    (void) w; (void) data;
    free(K.f);
    free(K.text);
    free(K.rows);
    K.f = NULL, K.text = NULL, K.rows = NULL, K.n = 0;
    K.win = NULL;
}

static void keep(const Persona *p)
{
    memset(&K.p, 0, sizeof K.p);
    snprintf(K.p.id, sizeof K.p.id, "%s", p->id);
    snprintf(K.p.dir, sizeof K.p.dir, "%s", p->dir);
    snprintf(K.p.name, sizeof K.p.name, "%s", p->name);
}

static void title(void)
{
    char t[300];
    /* TRANSLATORS: the knowledge window's title: a persona's name */
    snprintf(t, sizeof t, _("Knowledge of %s"), K.p.name);
    sx_set_title(K.app, K.win->win, t);
}

void knowledge_window(SxApp *app, const Persona *p, const char *chooser)
{
    if (K.win) {                    /* open: the persona asked for, to the front */
        if (strcmp(K.p.dir, p->dir)) {
            keep(p);
            title();
            say("");
            fill();
        }
        sx_window_present(K.win);
        return;
    }
    K.app = app;
    keep(p);
    snprintf(K.chooser, sizeof K.chooser, "%s", chooser);
    K.win = sx_window_new_named(app, "knowledge", "", 620, 460, 420, 300, paint, NULL, NULL);
    if (!K.win)
        return;
    title();
    K.head = sx_para_new(K.win, "", SX_LABEL_NORMAL);
    K.list = sx_list_new(K.win, NULL, 0, -1);
    sx_list_on_action(K.list, on_action, NULL);
    K.status = sx_label_new(K.win, "", SX_LABEL_DIM);
    K.add = sx_button_new(K.win, _("Add…"), SX_BUTTON_ACCENT);
    K.open = sx_button_new(K.win, _("Open folder"), SX_BUTTON_NORMAL);
    K.close = sx_button_new(K.win, _("Close"), SX_BUTTON_NORMAL);
    sx_widget_on_change(K.add, on_add, NULL);
    sx_widget_on_change(K.open, on_open, NULL);
    sx_widget_on_change(K.close, on_close, NULL);
    sx_window_take_drops(K.win, dropped, NULL);
    K.win->layout = layout;
    K.win->on_destroy = gone;
    fill();
    sx_window_focus(K.win, K.add);
}
