/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Tabs: a row of names, one of them chosen. The chosen one has the accent bar under it (as the
 * sidebar has it on the left), the others are quieter; a thin line runs under all of them.
 * A click or ← → chooses (on_change). Which widgets belong to which tab is the program's business
 * (slynxsys: form_tab, form_show_tab).
 *
 * More than fit (slynxedit with many files): they get narrower, the names cut with "…", down to a
 * least width; still too many, the row scrolls so the chosen one is in view, ‹ › at the ends show
 * there's more. Never drawn (or clicked) outside its place.
 *
 * Closable (sx_tabs_closable, slynxedit's files): each tab has its × on the right, and a middle
 * click anywhere on it closes it too; both call on_close(i), the program decides (asks when it's
 * not saved). A tab marked (sx_tabs_mark: not saved) shows ● there instead, × when the mouse is
 * on it. */
#include "slynx.h"
#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TABS 64

typedef struct {
    SxWidget base;
    char *names[MAX_TABS];
    int n, selected, hot;
    int off;                        /* scrolled this far (pixels) when they don't all fit */
    int closable, hot_x;            /* × on each; the mouse is on the hot tab's × */
    unsigned char marked[MAX_TABS];
    void (*on_close)(SxWidget *w, int i, void *data);
    void *close_data;
    int brand;                      /* "slynxterm": slynx as the rest, "term" bold in the accent (sx_tabs_brand) */
} Tabs;

int sx_brand_split(const char *name)
{
    size_t n = strlen(name);
    if (n > 5 && !strncmp(name, "slynx", 5))
        return 5;
    if (n > 2 && !strcmp(name + n - 2, "SX"))
        return (int) n - 2;
    return -1;
}

/* a slynx program's name, drawn in two colours: where the accent part starts, else 0 */
static int branded(Tabs *t, int i)
{
    int k = t->brand ? sx_brand_split(t->names[i]) : -1;
    return k > 0 ? k : 0;
}

static int x_w(SxWidget *w)          /* the room the × takes at a tab's right */
{
    return ((Tabs *) w)->closable ? sx_px(w->win->app, 22) : 0;
}

static int pad(SxApp *a)
{
    return sx_px(a, a->theme.padding);
}

static int natural_w(SxWidget *w, int i)
{
    SxApp *a = w->win->app;
    Tabs *t = (Tabs *) w;
    int k = branded(t, i);
    int tw = k ? sx_text_width_n(a, a->font, t->names[i], k) + sx_text_width(a, a->font_bold, t->names[i] + k)
               : sx_text_width(a, a->font, t->names[i]);
    return tw + 2 * pad(a) + x_w(w);
}

/* its width as laid out: natural, or a fair share when they don't all fit (not under a least) */
static int tab_w(SxWidget *w, int i)
{
    Tabs *t = (Tabs *) w;
    SxApp *a = w->win->app;
    int sum = 0, nat = natural_w(w, i);
    for (int k = 0; k < t->n; k++)
        sum += natural_w(w, k);
    if (w->w <= 0 || sum <= w->w)
        return nat;
    int share = w->w / t->n, least = sx_px(a, 120);
    if (share < least)
        share = least;
    return nat < share ? nat : share;
}

static int total_w(SxWidget *w)
{
    int sum = 0;
    for (int i = 0; i < ((Tabs *) w)->n; i++)
        sum += tab_w(w, i);
    return sum;
}

/* a name in w pixels: whole, or its start … its end (a file's number and ending are at its end) */
static void fit_middle(SxApp *a, const char *name, int w, char *out, size_t n)
{
    sx_text_fit_middle(a, a->font, name, w, out, n);
}

static void keep_in_view(SxWidget *w)
{
    Tabs *t = (Tabs *) w;
    int x = 0, edge = sx_px(w->win->app, 20);
    for (int i = 0; i < t->selected && i < t->n; i++)
        x += tab_w(w, i);
    int tw = t->selected < t->n ? tab_w(w, t->selected) : 0, max = total_w(w) - w->w;
    if (x - t->off < edge)
        t->off = x - edge;
    if (x + tw - t->off > w->w - edge)
        t->off = x + tw - w->w + edge;
    if (t->off > max)
        t->off = max;
    if (t->off < 0)
        t->off = 0;
}

static void paint(SxWidget *w, SxCanvas *c)
{
    Tabs *t = (Tabs *) w;
    SxApp *a = w->win->app;
    SxTheme *th = &a->theme;
    int bar = sx_px(a, 3) > 1 ? sx_px(a, 3) : 2, line = sx_px(a, 1) > 0 ? sx_px(a, 1) : 1;
    sx_fill(c, &th->border, w->x, w->y + w->h - line, w->w, line);
    keep_in_view(w);
    sx_canvas_clip(c, w->x, w->y, w->w, w->h);  /* never past its place (over a program's buttons) */
    int x = w->x - t->off;
    for (int i = 0; i < t->n; i++) {
        int tw = tab_w(w, i);
        if (x + tw < w->x || x > w->x + w->w) {
            x += tw;
            continue;
        }
        if (i == t->selected) {         /* the open one: a soft accent behind it, so it reads as a tab
                                         *, not only the line under it */
            XftColor tint;
            int r = sx_px(a, th->radius);
            sx_color_mix(a, &th->bg, &th->accent, 16, &tint);
            sx_rrect(c, &tint, x, w->y, tw, w->h - line + r, r);    /* the lower corners hide under the line */
        } else if (i == t->hot && w->hover) {
            XftColor hv;
            int r = sx_px(a, th->radius);
            sx_color_mix(a, &th->bg, &th->fg, th->hover, &hv);
            sx_rrect(c, &hv, x, w->y, tw, w->h - line + r, r);
        }
        const XftColor *ink = w->disabled ? &th->disabled : i == t->selected || (i == t->hot && w->hover) ? &th->fg : &th->dim;
        char fit[512];                  /* narrower than its name: cut in the middle with "…" */
        int room = tw - 2 * pad(a) - x_w(w);
        int ty = w->y + (w->h - bar - sx_font_height(a->font)) / 2;
        int k = branded(t, i);
        int whole = sx_text_width_n(a, a->font, t->names[i], k) + sx_text_width(a, a->font_bold, t->names[i] + k);
        if (k && whole <= room) {       /* slynx (miller) as the rest, its own part bold in the accent */
            sx_text_n(c, a->font, ink, x + pad(a), ty, t->names[i], k);
            sx_text(c, a->font_bold, w->disabled ? &th->disabled : &th->accent,
                    x + pad(a) + sx_text_width_n(a, a->font, t->names[i], k), ty, t->names[i] + k);
        } else {
            fit_middle(a, t->names[i], room > 1 ? room : 1, fit, sizeof fit);
            sx_text(c, a->font, ink, x + pad(a), ty, fit);
        }
        if (t->closable) {              /* × (or ● when not saved, × again under the mouse) */
            double cx = x + tw - pad(a) - x_w(w) / 2.0 + sx_px(a, 4), cy = w->y + (w->h - bar) / 2.0;
            double s = sx_px(a, 4), lw = sx_px(a, 1) > 0 ? 1.4 * sx_px(a, 1) : 1.4;
            int on_x = i == t->hot && w->hover && t->hot_x;
            if (on_x) {
                XftColor hv;
                sx_color_mix(a, &th->bg, &th->fg, th->hover * 2, &hv);
                sx_rrect(c, &hv, (int) (cx - s - sx_px(a, 4)), (int) (cy - s - sx_px(a, 4)), (int) (2 * s) + sx_px(a, 8),
                         (int) (2 * s) + sx_px(a, 8), sx_px(a, 3));
            }
            if (t->marked[i] && !on_x) {
                sx_circle(c, ink, cx, cy, s * 0.8);
            } else if (i == t->selected || i == t->hot || t->marked[i]) {   /* on the others: quiet until near */
                sx_line(c, on_x ? &th->fg : &th->dim, cx - s, cy - s, cx + s, cy + s, lw);
                sx_line(c, on_x ? &th->fg : &th->dim, cx - s, cy + s, cx + s, cy - s, lw);
            }
        }
        if (i == t->selected)
            sx_fill(c, &th->accent, x, w->y + w->h - bar, tw, bar);
        if (i == t->selected && w->focus)
            sx_focus_ring(w, c, x + sx_px(a, 2), w->y + sx_px(a, 2), tw - sx_px(a, 4), w->h - bar - sx_px(a, 4));
        x += tw;
    }
    /* more to the left / right: ‹ › on a patch of the background */
    int ew = sx_px(a, 20);
    if (t->off > 0) {
        sx_fill(c, &th->bg, w->x, w->y, ew, w->h - line);
        sx_text(c, a->font, &th->dim, w->x + sx_px(a, 2), w->y + (w->h - bar - sx_font_height(a->font)) / 2, "‹");
    }
    if (total_w(w) - t->off > w->w) {
        sx_fill(c, &th->bg, w->x + w->w - ew, w->y, ew, w->h - line);
        sx_text(c, a->font, &th->dim, w->x + w->w - ew + sx_px(a, 2), w->y + (w->h - bar - sx_font_height(a->font)) / 2, "›");
    }
    sx_canvas_unclip(c);
}

static void size(SxWidget *w, int *width, int *height)
{
    Tabs *t = (Tabs *) w;
    int sum = 0;
    for (int i = 0; i < t->n; i++)
        sum += natural_w(w, i);
    *width = sum;
    *height = sx_control_height(w->win->app) + sx_px(w->win->app, 4);
}

static int tab_at(SxWidget *w, int x)
{
    Tabs *t = (Tabs *) w;
    int ew = sx_px(w->win->app, 20);
    if (t->off > 0 && x < ew)                   /* ‹: the one before */
        return t->selected > 0 ? t->selected - 1 : 0;
    if (total_w(w) - t->off > w->w && x >= w->w - ew)   /* ›: the one after */
        return t->selected + 1 < t->n ? t->selected + 1 : t->selected;
    x += t->off;
    for (int i = 0, tx = 0; i < t->n; i++) {
        tx += tab_w(w, i);
        if (x < tx)
            return i;
    }
    return -1;
}

static void choose(SxWidget *w, int i)
{
    Tabs *t = (Tabs *) w;
    if (i < 0 || i >= t->n || i == t->selected)
        return;
    t->selected = i;
    sx_widget_redraw(w);
    sx_widget_changed(w);
}

/* x (in the widget) on tab i's × */
static int on_x(SxWidget *w, int i, int x)
{
    Tabs *t = (Tabs *) w;
    if (!t->closable || i < 0)
        return 0;
    int tx = -t->off;
    for (int k = 0; k < i; k++)
        tx += tab_w(w, k);
    int right = tx + tab_w(w, i);
    return x >= right - pad(w->win->app) - x_w(w) && x < right;
}

static void press(SxWidget *w, int x, int y, int button)
{
    (void) y;
    Tabs *t = (Tabs *) w;
    int i = tab_at(w, x);
    if (t->closable && i >= 0 && t->on_close && (button == Button2 || (button == Button1 && on_x(w, i, x)))) {
        t->on_close(w, i, t->close_data);
        return;
    }
    if (button == Button1)
        choose(w, i);
}

static void motion(SxWidget *w, int x, int y)
{
    (void) y;
    Tabs *t = (Tabs *) w;
    int h = tab_at(w, x), hx = on_x(w, h, x);
    if (h != t->hot || hx != t->hot_x) {
        t->hot = h;
        t->hot_x = hx;
        sx_widget_redraw(w);
    }
}

static int key(SxWidget *w, KeySym ks, const char *text, unsigned state)
{
    (void) text; (void) state;
    Tabs *t = (Tabs *) w;
    if (ks == XK_Left || ks == XK_KP_Left) {
        choose(w, t->selected - 1);
        return 1;
    }
    if (ks == XK_Right || ks == XK_KP_Right) {
        choose(w, t->selected + 1);
        return 1;
    }
    return 0;
}

static void destroy(SxWidget *w)
{
    Tabs *t = (Tabs *) w;
    for (int i = 0; i < t->n; i++)
        free(t->names[i]);
}

static const SxClass TABS = { .name = "tabs", .paint = paint, .size = size, .press = press, .motion = motion,
                              .key = key, .destroy = destroy };

SxWidget *sx_tabs_new(SxWindow *win, const char *const *names, int n, int selected)
{
    Tabs *t = calloc(1, sizeof *t);
    t->base.cls = &TABS;
    t->base.visible = t->base.focusable = 1;
    t->n = n < MAX_TABS ? n : MAX_TABS;
    for (int i = 0; i < t->n; i++)
        t->names[i] = strdup(sx_tr(names[i]));   /* tab names: always words to read (N_ where defined) */
    t->selected = selected;
    t->hot = -1;
    sx_window_add(win, &t->base);
    return &t->base;
}

int sx_tabs_get(SxWidget *w)
{
    return ((Tabs *) w)->selected;
}

void sx_tabs_set(SxWidget *w, int selected)
{
    ((Tabs *) w)->selected = selected;
    sx_widget_redraw(w);
}

void sx_tabs_closable(SxWidget *w, void (*on_close)(SxWidget *w, int i, void *data), void *data)
{
    Tabs *t = (Tabs *) w;
    t->closable = on_close != NULL;
    t->on_close = on_close;
    t->close_data = data;
    sx_widget_redraw(w);
}

void sx_tabs_mark(SxWidget *w, int i, int on)
{
    Tabs *t = (Tabs *) w;
    if (i >= 0 && i < t->n && t->marked[i] != on) {
        t->marked[i] = (unsigned char) on;
        sx_widget_redraw(w);
    }
}

/* slynx programs' names in two colours: "slynx" as the rest, its own part bold in the accent
 * (slynxsys → Programs: slynxnav, slynxterm …) */
void sx_tabs_brand(SxWidget *w, int on)
{
    ((Tabs *) w)->brand = on;
    sx_widget_redraw(w);
}
