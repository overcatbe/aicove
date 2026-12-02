/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* What all widgets share: place, size, visibility, the callback, and the state colours.
 *
 * A widget is a struct that starts with an SxWidget, plus a class: a table of what it does
 * when it is painted, pressed, dragged, typed at. The window does the rest (window.c). */
#include "slynx.h"
#include <stdlib.h>
#include <string.h>

void sx_widget_place(SxWidget *w, int x, int y, int width, int height)
{
    w->x = x;
    w->y = y;
    w->w = width;
    w->h = height;
    sx_widget_redraw(w);
}

void sx_widget_size(SxWidget *w, int *width, int *height)
{
    *width = *height = 0;
    if (w->cls->size)
        w->cls->size(w, width, height);
}

void sx_widget_show(SxWidget *w, int visible)
{
    w->visible = visible;
    if (!visible && w->win->focus == w)
        sx_window_focus(w->win, NULL);
    sx_widget_redraw(w);
}

void sx_widget_disable(SxWidget *w, int disabled)
{
    w->disabled = disabled;
    sx_widget_redraw(w);
}

void sx_widget_on_change(SxWidget *w, SxCallback cb, void *data)
{
    w->on_change = cb;
    w->data = data;
}

void sx_widget_tip(SxWidget *w, const char *text)
{
    free(w->tip);
    w->tip = text && *text ? strdup(text) : NULL;
}

void sx_widget_changed(SxWidget *w)
{
    if (w->on_change)
        w->on_change(w, w->data);
}

void sx_widget_redraw(SxWidget *w)
{
    if (w->win)
        sx_window_redraw(w->win);
}

/* The colour something is drawn in right now: the base colour, a bit toward the text colour
 * under the mouse, more when pressed, faded toward the background when switched off.
 * (The XftColor needs no freeing: on a true-colour screen it's just a number.) */
void sx_state_color(SxWidget *w, const XftColor *base, XftColor *out)
{
    SxApp *a = w->win->app;
    SxTheme *t = &a->theme;
    if (w->disabled)
        sx_color_mix(a, base, &t->bg, 50, out);
    else if (w->pressed)
        sx_color_mix(a, base, &t->fg, t->pressed, out);
    else if (w->hover)
        sx_color_mix(a, base, &t->fg, t->hover, out);
    else
        *out = *base;
}

/* the ring around what the keyboard is on: a thin line in the focus colour, just outside */
void sx_focus_ring(SxWidget *w, SxCanvas *c, int x, int y, int width, int height)
{
    if (!w->focus || w->disabled || !w->win->keyboard)
        return;                     /* only while you're using the keyboard, like GTK */
    SxApp *a = w->win->app;
    int g = sx_px(a, 2), lw = sx_px(a, 1) > 0 ? sx_px(a, 1) : 1;
    x -= g;
    y -= g;
    width += 2 * g;
    height += 2 * g;
    const XftColor *f = &a->theme.focus;
    sx_fill(c, f, x, y, width, lw);
    sx_fill(c, f, x, y + height - lw, width, lw);
    sx_fill(c, f, x, y, lw, height);
    sx_fill(c, f, x + width - lw, y, lw, height);
}

void sx_widget_raise(SxWidget *w)
{
    SxWindow *win = w->win;
    for (int i = 0; i < win->n_widgets; i++)
        if (win->widgets[i] == w) {
            for (int k = i; k + 1 < win->n_widgets; k++)
                win->widgets[k] = win->widgets[k + 1];
            win->widgets[win->n_widgets - 1] = w;
            break;
        }
    sx_widget_redraw(w);
}
