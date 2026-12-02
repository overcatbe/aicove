/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A window of its own for one thing's settings (a network connection, a VPN …): the same form
 * as a page, with a strip at the bottom for what happened and the window's buttons. Several can be
 * open at once; each lives until it is closed, then calls back so its owner can forget it. */
#include "sys.h"
#include <X11/keysym.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define MAX_BUTTONS 4

struct SysDialog {
    SxWindow *win;
    SxScroll *scroll;
    SysForm *form;
    SysPage page;                   /* the form's "page": its title and the sentence under it */
    char title[160], about[400];
    SxWidget *heading, *status, *button[MAX_BUTTONS];
    int n_button;
    void *data;
    void (*gone)(SysDialog *d, void *data);
};

static int bar_height(SxApp *a)
{
    return sx_control_height(a) + 2 * sx_px(a, a->theme.padding);
}

static void paint(SxWindow *w, SxCanvas *c, void *data)
{
    (void) data;
    SxTheme *t = &w->app->theme;
    sx_fill(c, &t->border, 0, w->h - bar_height(w->app), w->w, 1);
}

static void layout(SxWindow *w, void *data)
{
    SysDialog *d = data;
    SxApp *a = w->app;
    int pad = sx_px(a, a->theme.padding), ch = sx_control_height(a), bar = bar_height(a), bw, bh;
    int x = 3 * pad, right = w->w - 3 * pad;
    sx_widget_size(d->heading, &bw, &bh);
    sx_widget_place(d->heading, x, 2 * pad, right - x, bh);
    int top = 3 * pad + bh;
    sx_scroll_area(d->scroll, 0, top, w->w, w->h - bar - top);
    int width = right - x;
    if (width > sx_px(a, 820) && !form_is_full_width(d->form))     /* two columns: the whole width */
        width = sx_px(a, 820);
    form_grow_height(d->form, w->h - bar - top);
    form_layout(d->form, x, width);
    /* the buttons at the right, in the order they were added, left to right: Close first, the
     * action last, rightmost (as in every slynx window); the status takes what's left */
    int by = w->h - bar + pad, total = 0;
    for (int i = 0; i < d->n_button; i++) {
        sx_widget_size(d->button[i], &bw, &bh);
        total += bw + (i ? pad : 0);
    }
    int bx = right - total;
    sx_widget_place(d->status, x, by, bx - 2 * pad - x, ch);
    for (int i = 0; i < d->n_button; i++) {
        sx_widget_size(d->button[i], &bw, &bh);
        sx_widget_place(d->button[i], bx, by, bw, ch);
        bx += bw + pad;
    }
}

/* Escape closes it, as every slynx dialog */
static int dialog_key(SxWindow *w, KeySym ks, unsigned state, void *data)
{
    (void) state; (void) data;
    if (ks != XK_Escape)
        return 0;
    sx_window_close(w);
    return 1;
}

static void destroyed(SxWindow *w, void *data)
{
    (void) w;
    SysDialog *d = data;
    if (d->gone)
        d->gone(d, d->data);
    form_free(d->form);
    free(d);
}

SysDialog *sys_dialog_new(const char *title, const char *about, int width, int height,
                          void (*gone)(SysDialog *d, void *data), void *data)
{
    SxApp *app = sys_app();
    if (!app)
        return NULL;
    SysDialog *d = calloc(1, sizeof *d);
    snprintf(d->title, sizeof d->title, "%s", sx_tr(title));     /* N_() at the caller is enough */
    snprintf(d->about, sizeof d->about, "%s", about ? about : "");
    d->page = (SysPage) { .name = d->title, .about = d->about };
    d->data = data;
    d->gone = gone;
    d->win = sx_window_new(app, d->title, width, height, 420, 300, paint, NULL, d);
    d->win->on_destroy = destroyed;
    d->win->on_key = dialog_key;
    d->scroll = sx_scroll_new(d->win);
    d->heading = sx_label_new(d->win, d->title, SX_LABEL_HEADING);
    d->status = sx_label_new(d->win, "", SX_LABEL_DIM);
    d->form = form_new(d->win, d->scroll, &d->page);
    return d;
}

SysForm *sys_dialog_form(SysDialog *d)
{
    return d->form;
}

void *sys_dialog_data(SysDialog *d)
{
    return d->data;
}

SxWidget *sys_dialog_button(SysDialog *d, const char *text, int style, void (*cb)(SxWidget *w, void *data))
{
    if (d->n_button == MAX_BUTTONS)
        return NULL;
    SxWidget *b = sx_button_new(d->win, sx_tr(text), style);
    sx_widget_on_change(b, cb, d);
    d->button[d->n_button++] = b;
    return b;
}

void sys_dialog_ready(SysDialog *d)
{
    d->win->layout = layout;            /* only now: the widgets are all there */
    sx_window_relayout(d->win);
}

void sys_dialog_status(SysDialog *d, const char *text)
{
    sx_label_set(d->status, text);
}

void sys_dialog_raise(SysDialog *d)
{
    sx_window_present(d->win);       /* also from minimized */
}

/* by the mouse (the row just clicked), on the screen: a row's own window opens where you look
 * (details under a long list ended up "in nirvana") */
void sys_dialog_near_pointer(SysDialog *d)
{
    SxApp *a = d->win->app;
    Window r, ch;
    int x, y, wx, wy;
    unsigned mask;
    if (!XQueryPointer(a->dpy, a->root, &r, &ch, &x, &y, &wx, &wy, &mask))
        return;
    int sw = DisplayWidth(a->dpy, a->screen), sh = DisplayHeight(a->dpy, a->screen);
    int w = d->win->w, h = d->win->h, gap = sx_px(a, 24);
    int nx = x + gap + w <= sw ? x + gap : x - gap - w;     /* right of the pointer, else left of it */
    int ny = y - h / 3;
    if (nx < 0)
        nx = 0;
    if (ny + h > sh)
        ny = sh - h;
    if (ny < 0)
        ny = 0;
    sx_window_move(d->win, nx, ny, w, h);
}

/* a row's details to read (a ChangeLog entry, `wg show`): a window of its own by the mouse, the
 * text in it, Close. One at a time: a new one replaces the one before. */
static SysDialog *INFO;

static void info_gone(SysDialog *d, void *data)
{
    (void) d; (void) data;
    INFO = NULL;
}

static void info_close(SxWidget *w, void *data)
{
    (void) w;
    sys_dialog_close(data);
}

void sys_info_window(const char *title, const char *text)
{
    if (INFO)
        sys_dialog_close(INFO);
    INFO = sys_dialog_new(title, "", 720, 520, info_gone, NULL);
    if (!INFO)
        return;
    SysForm *f = sys_dialog_form(INFO);
    form_wide(f, sx_para_new(form_window(f), text && *text ? text : _("Nothing to show."), SX_LABEL_NORMAL));
    sys_dialog_button(INFO, _("Close"), SX_BUTTON_ACCENT, info_close);
    sys_dialog_ready(INFO);
    sys_dialog_near_pointer(INFO);
}

void sys_dialog_close(SysDialog *d)
{
    sx_window_close(d->win);
}
