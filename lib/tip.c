/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Tooltips: a short text next to the mouse when it rests on something that is only an icon
 * (a list's row icons: "Copy password", "Delete"…).
 *
 * A widget says what is under the mouse and where (sx_tip, a box in its window); after half a
 * second of the mouse staying inside it, a small bubble with the text shows by the pointer. It
 * goes once the mouse leaves the box or its widget, on a click (sx_tip_hide), or when another one
 * comes. One at a time for the whole program. The bubble takes neither mouse nor keyboard. */
#include "slynx.h"
#include <stdlib.h>
#include <string.h>

#define TIP_WAIT_MS 500
#define TIP_POLL_MS 150

static struct {
    SxWidget *owner;            /* the widget it belongs to, NULL none */
    int x, y, w, h;             /* the box in the owner's window */
    char text[160];
    int wait, poll;             /* timers */
    SxWindow *bubble;
} T;

static SxApp *app_of(void)
{
    return T.owner ? T.owner->win->app : NULL;
}

static void close_bubble(void)
{
    if (T.bubble) {
        T.bubble->on_destroy = NULL;
        sx_window_close(T.bubble);
        T.bubble = NULL;
    }
}

void sx_tip_hide(void)
{
    SxApp *a = app_of();
    if (a && T.wait)
        sx_after_cancel(a, T.wait);
    if (a && T.poll)
        sx_after_cancel(a, T.poll);
    T.wait = T.poll = 0;
    close_bubble();
    T.owner = NULL;
}

/* the pointer still in the box, and the widget still under it? */
static int still_there(void)
{
    SxWidget *o = T.owner;
    if (!o || !o->visible || !o->hover)
        return 0;
    Window r, ch;
    int rx, ry, wx, wy;
    unsigned mask;
    if (!XQueryPointer(o->win->app->dpy, o->win->win, &r, &ch, &rx, &ry, &wx, &wy, &mask))
        return 0;
    return wx >= T.x && wy >= T.y && wx < T.x + T.w && wy < T.y + T.h;
}

static void poll_fired(SxApp *a, void *data)
{
    (void) data;
    T.poll = 0;
    if (!still_there()) {
        sx_tip_hide();
        return;
    }
    T.poll = sx_after(a, TIP_POLL_MS, poll_fired, NULL);
}

static void paint(SxWindow *w, SxCanvas *c, void *data)
{
    (void) data;
    SxApp *a = w->app;
    SxTheme *t = &a->theme;
    sx_rrect_border(c, &t->sidebar, &t->border, 0, 0, w->w, w->h, sx_px(a, t->radius), 1);
    int pad = sx_px(a, t->spacing);
    sx_text(c, a->font_small, &t->fg, pad, (w->h - sx_font_height(a->font_small)) / 2, T.text);
}

static void bubble_gone(SxWindow *w, void *data)
{
    (void) w; (void) data;
    T.bubble = NULL;
}

static void wait_fired(SxApp *a, void *data)
{
    (void) data;
    T.wait = 0;
    if (!still_there()) {
        sx_tip_hide();
        return;
    }
    Window r, ch;
    int rx, ry, wx, wy;
    unsigned mask;
    XQueryPointer(a->dpy, a->root, &r, &ch, &rx, &ry, &wx, &wy, &mask);
    int pad = sx_px(a, a->theme.spacing);
    int bw = sx_text_width(a, a->font_small, T.text) + 2 * pad, bh = sx_font_height(a->font_small) + pad;
    T.bubble = sx_bubble_new(a, rx + sx_px(a, 12), ry + sx_px(a, 18), bw, bh, paint, NULL, NULL);
    if (T.bubble)
        T.bubble->on_destroy = bubble_gone;
    T.poll = sx_after(a, TIP_POLL_MS, poll_fired, NULL);
}

void sx_tip(SxWidget *owner, int x, int y, int w, int h, const char *text)
{
    if (T.owner == owner && T.x == x && T.y == y && T.w == w && T.h == h && text && !strcmp(T.text, text))
        return;                         /* the same one: let it be */
    sx_tip_hide();
    if (!owner || !text || !*text)
        return;
    T.owner = owner;
    T.x = x, T.y = y, T.w = w, T.h = h;
    strncpy(T.text, text, sizeof T.text - 1);
    T.text[sizeof T.text - 1] = 0;
    T.wait = sx_after(owner->win->app, TIP_WAIT_MS, wait_fired, NULL);
}

void sx_tip_forget(SxWidget *w)             /* a widget going away: its tip with it */
{
    if (T.owner == w)
        sx_tip_hide();
}
