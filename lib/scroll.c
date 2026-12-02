/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Scrolling. A scroll region is a rectangle of the window; the widgets placed in it keep their
 * position in the content (cy), and their real y is cy minus how far the region is scrolled.
 * The window (window.c) clips them to the region, sends the wheel here and draws the bar. */
#include "slynx.h"
#include <stdlib.h>

SxScroll *sx_scroll_new(SxWindow *win)
{
    if (win->n_scrolls == SX_MAX_SCROLLS)
        return NULL;
    SxScroll *s = calloc(1, sizeof *s);
    s->win = win;
    win->scrolls[win->n_scrolls++] = s;
    return s;
}

static int max_offset(SxScroll *s)
{
    return s->content > s->h ? s->content - s->h : 0;
}

/* every widget of the region to where the content is now */
static void reposition(SxScroll *s)
{
    SxWindow *win = s->win;
    for (int i = 0; i < win->n_widgets; i++) {
        SxWidget *wd = win->widgets[i];
        if (wd->scroll == s)
            wd->y = s->y + wd->cy - s->offset;
    }
    sx_window_redraw(win);
}

static void clamp(SxScroll *s)
{
    if (s->offset > max_offset(s))
        s->offset = max_offset(s);
    if (s->offset < 0)
        s->offset = 0;
}

void sx_scroll_area(SxScroll *s, int x, int y, int w, int h)
{
    s->x = x;
    s->y = y;
    s->w = w;
    s->h = h;
    clamp(s);
    reposition(s);
}

void sx_scroll_place(SxScroll *s, SxWidget *wd, int x, int cy, int width, int height)
{
    wd->scroll = s;
    wd->cy = cy;
    sx_widget_place(wd, x, s->y + cy - s->offset, width, height);
}

void sx_scroll_content(SxScroll *s, int height)
{
    s->content = height;
    clamp(s);
    reposition(s);
}

void sx_scroll_to(SxScroll *s, int offset)
{
    int was = s->offset;
    s->offset = offset;
    clamp(s);
    if (s->offset != was)
        reposition(s);
}

void sx_scroll_show(SxScroll *s, SxWidget *wd)
{
    int margin = sx_px(s->win->app, s->win->app->theme.padding);
    /* taller than the view and partly on it (a long list, a sidebar you just clicked): it's there
     * already; scrolling to its top would only make the view jump */
    if (wd->h > s->h - 2 * margin && wd->cy < s->offset + s->h && wd->cy + wd->h > s->offset)
        return;
    if (wd->cy - margin < s->offset)
        sx_scroll_to(s, wd->cy - margin);
    else if (wd->cy + wd->h + margin > s->offset + s->h)
        sx_scroll_to(s, wd->cy + wd->h + margin - s->h);
}

/* the thumb: as tall as the part you see, as far down as you are; on the region's right edge */
int sx_scroll_bar(SxScroll *s, int *x, int *y, int *w, int *h)
{
    if (s->content <= s->h || s->h <= 0)
        return 0;
    SxApp *a = s->win->app;
    int bw = sx_px(a, 6), inset = sx_px(a, 2);
    int track = s->h - 2 * inset;
    int th = track * s->h / s->content;
    if (th < sx_px(a, 24))
        th = sx_px(a, 24);
    *w = bw;
    *x = s->x + s->w - bw - inset;
    *h = th;
    *y = s->y + inset + (int) ((long) (track - th) * s->offset / max_offset(s));
    return 1;
}
