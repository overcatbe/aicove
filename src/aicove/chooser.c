/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* aicove --choose file|folder|save START [NAME]: a small window to pick a file or a folder, or a
 * name to save under; the path goes to stdout, nothing when cancelled (exit 1). AIcove runs itself
 * this way wherever it needs one (a picture for a persona, a story to open, the models folder …),
 * the same way slynx asks millerSX, so it needs no file manager and no GTK.
 *
 * A click on a folder opens it, a click on a file takes its name; Up, Home and the path on top
 * (type one, Enter) go elsewhere; OK (or Enter in the name) takes it. Hidden files stay hidden. */
#define _GNU_SOURCE
#include "slynx.h"
#include "chooser.h"
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

enum { K_FILE, K_FOLDER, K_SAVE };

typedef struct {
    char *name;
    int dir;
} Item;

static struct {
    SxApp *app;
    SxWindow *win;
    SxWidget *up, *home, *path, *list, *name_l, *name, *status, *cancel, *ok;
    int kind;
    char dir[PATH_MAX];
    Item *items;
    int n;
    const char **rows;
    char result[PATH_MAX];
    int done;
} C;

static int item_cmp(const void *a, const void *b)
{
    const Item *x = a, *y = b;
    if (x->dir != y->dir)
        return y->dir - x->dir;         /* folders first */
    return strcasecmp(x->name, y->name);
}

static void forget(void)
{
    for (int i = 0; i < C.n; i++)
        free(C.items[i].name);
    free(C.items);
    for (int i = 0; i < C.n; i++)
        free((char *) C.rows[i]);
    free(C.rows);
    C.items = NULL, C.rows = NULL, C.n = 0;
}

static void go(const char *dir)
{
    char real[PATH_MAX];
    if (!realpath(dir, real)) {
        sx_label_set(C.status, _("That folder isn't there."));
        return;
    }
    DIR *d = opendir(real);
    if (!d) {
        sx_label_set(C.status, _("That folder can't be read."));
        return;
    }
    forget();
    snprintf(C.dir, sizeof C.dir, "%s", real);
    int cap = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char full[PATH_MAX + 260];
        struct stat st;
        snprintf(full, sizeof full, "%s/%s", strcmp(C.dir, "/") ? C.dir : "", e->d_name);
        if (stat(full, &st) != 0)
            continue;
        int isdir = S_ISDIR(st.st_mode);
        if (C.kind == K_FOLDER && !isdir)
            continue;
        if (C.n == cap) {
            cap = cap ? cap * 2 : 64;
            C.items = realloc(C.items, sizeof *C.items * (size_t) cap);
        }
        C.items[C.n++] = (Item) { strdup(e->d_name), isdir };
    }
    closedir(d);
    if (C.n > 1)
        qsort(C.items, (size_t) C.n, sizeof *C.items, item_cmp);
    C.rows = calloc((size_t) (C.n ? C.n : 1), sizeof *C.rows);
    for (int i = 0; i < C.n; i++) {
        char r[300];
        snprintf(r, sizeof r, "%s%s", C.items[i].name, C.items[i].dir ? "/" : "");
        C.rows[i] = strdup(r);
    }
    sx_list_set_items(C.list, C.rows, C.n, -1);
    sx_entry_set(C.path, C.dir);
    sx_label_set(C.status, C.n ? "" : _("Empty"));
    sx_widget_disable(C.up, !strcmp(C.dir, "/"));
}

static void finish(const char *path)
{
    snprintf(C.result, sizeof C.result, "%s", path);
    C.done = 1;
    sx_window_close(C.win);
}

static void on_ok(SxWidget *w, void *d)
{
    (void) w; (void) d;
    if (C.kind == K_FOLDER) {
        finish(C.dir);
        return;
    }
    const char *name = sx_entry_get(C.name);
    if (!*name || strchr(name, '/')) {
        sx_label_set(C.status, C.kind == K_SAVE ? _("Please give it a name (without \"/\").") : _("Pick a file first."));
        return;
    }
    char full[PATH_MAX + 260];
    snprintf(full, sizeof full, "%s/%s", strcmp(C.dir, "/") ? C.dir : "", name);
    struct stat st;
    if (C.kind == K_FILE && (stat(full, &st) != 0 || !S_ISREG(st.st_mode))) {
        sx_label_set(C.status, _("That file isn't there."));
        return;
    }
    finish(full);
}

static void on_cancel(SxWidget *w, void *d)
{
    (void) w; (void) d;
    sx_window_close(C.win);
}

static void on_up(SxWidget *w, void *d)
{
    (void) w; (void) d;
    char up[PATH_MAX];
    snprintf(up, sizeof up, "%s", C.dir);
    char *slash = strrchr(up, '/');
    if (slash && slash != up)
        *slash = 0;
    else
        snprintf(up, sizeof up, "/");
    go(up);
}

static void on_home(SxWidget *w, void *d)
{
    (void) w; (void) d;
    const char *h = getenv("HOME");
    go(h && *h ? h : "/");
}

static void on_path(SxWidget *w, void *d)
{
    (void) d;
    go(sx_entry_get(w));
}

static void on_pick(SxWidget *w, void *d)
{
    (void) d;
    int i = sx_list_get(w);
    if (i < 0 || i >= C.n)
        return;
    if (C.items[i].dir) {
        char next[PATH_MAX + 260];
        snprintf(next, sizeof next, "%s/%s", strcmp(C.dir, "/") ? C.dir : "", C.items[i].name);
        go(next);
    } else if (C.name) {
        sx_entry_set(C.name, C.items[i].name);
    }
}

static void on_name(SxWidget *w, void *d)
{
    (void) w;
    on_ok(NULL, d);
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
    sx_widget_size(C.up, &bw, &bh);
    sx_widget_place(C.up, x, y, bw, ch);
    int hx = x + bw + pad;
    sx_widget_size(C.home, &bw, &bh);
    sx_widget_place(C.home, hx, y, bw, ch);
    int px = hx + bw + pad;
    sx_widget_place(C.path, px, y, right - px, ch);
    y += ch + pad;
    int bottom = w->h - 2 * pad - ch;               /* the buttons' line */
    int name_h = C.name ? ch + pad : 0;
    sx_widget_place(C.list, x, y, right - x, bottom - pad - name_h - y);
    if (C.name) {
        int ny = bottom - pad - ch;
        sx_widget_size(C.name_l, &bw, &bh);
        sx_widget_place(C.name_l, x, ny, bw, ch);
        sx_widget_place(C.name, x + bw + pad, ny, right - x - bw - pad, ch);
    }
    sx_widget_size(C.ok, &bw, &bh);
    int bx = right - bw;
    sx_widget_place(C.ok, bx, bottom, bw, ch);
    sx_widget_size(C.cancel, &bw, &bh);
    bx -= pad + bw;
    sx_widget_place(C.cancel, bx, bottom, bw, ch);
    sx_widget_place(C.status, x, bottom, bx - pad - x, ch);
}

int chooser_main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: aicove --choose file|folder|save START [NAME]\n");
        return 2;
    }
    C.kind = !strcmp(argv[2], "folder") ? K_FOLDER : !strcmp(argv[2], "save") ? K_SAVE : K_FILE;
    C.app = sx_open();
    if (!C.app)
        return 1;
    const char *title = C.kind == K_FOLDER ? _("Choose a folder") : C.kind == K_SAVE ? _("Save as") : _("Choose a file");
    C.win = sx_window_new_named(C.app, "chooser", title, 720, 520, 480, 360, paint, NULL, NULL);
    C.up = sx_button_new(C.win, _("Up"), SX_BUTTON_NORMAL);
    C.home = sx_button_new(C.win, _("Home"), SX_BUTTON_NORMAL);
    C.path = sx_entry_new(C.win, "", NULL);
    C.list = sx_list_new(C.win, NULL, 0, -1);
    if (C.kind != K_FOLDER) {
        C.name_l = sx_label_new(C.win, C.kind == K_SAVE ? _("Name") : _("File"), SX_LABEL_NORMAL);
        C.name = sx_entry_new(C.win, argc > 4 && C.kind == K_SAVE ? argv[4] : "", NULL);
        sx_widget_on_change(C.name, on_name, NULL);     /* Enter in the field */
    }
    C.status = sx_label_new(C.win, "", SX_LABEL_DIM);
    C.cancel = sx_button_new(C.win, _("Cancel"), SX_BUTTON_NORMAL);
    C.ok = sx_button_new(C.win, C.kind == K_SAVE ? _("Save") : C.kind == K_FOLDER ? _("Choose this folder") : _("Open"),
                         SX_BUTTON_ACCENT);
    sx_widget_on_change(C.up, on_up, NULL);
    sx_widget_on_change(C.home, on_home, NULL);
    sx_widget_on_change(C.path, on_path, NULL);
    sx_widget_on_change(C.list, on_pick, NULL);
    sx_widget_on_change(C.cancel, on_cancel, NULL);
    sx_widget_on_change(C.ok, on_ok, NULL);
    C.win->layout = layout;
    go(argv[3]);
    if (!C.n && access(C.dir, R_OK) != 0)
        on_home(NULL, NULL);
    sx_window_focus(C.win, C.name ? C.name : C.list);
    sx_window_relayout(C.win);
    sx_main(C.app);
    sx_close(C.app);
    if (!C.done)
        return 1;
    printf("%s\n", C.result);
    return 0;
}

/* where AIcove itself is, to run itself as the chooser */
const char *chooser_self(void)
{
    static char self[PATH_MAX];
    if (!*self) {
        ssize_t k = readlink("/proc/self/exe", self, sizeof self - 1);
        if (k > 0)
            self[k] = 0;
        else
            snprintf(self, sizeof self, "aicove");
        /* updated while running: the kernel calls the old file "… (deleted)"; the new one is at the
         * same path, and that's the one to run */
        size_t len = strlen(self);
        if (len > 10 && !strcmp(self + len - 10, " (deleted)"))
            self[len - 10] = 0;
    }
    return self;
}
