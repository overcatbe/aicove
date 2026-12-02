/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The sidebar of a big window: pages to pick, grouped under headings that can't be picked.
 * Items can be hidden (a search shows only what matches); a heading hides with its last item. */
#include "slynx.h"
#include <X11/keysym.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *text;
    int id;                 /* the item's id; -1 for a heading */
    int hidden;
    char *icon;             /* its icon's name (sx_sidebar_item_icon), NULL none */
    SxImage *im;            /* loaded on the first paint */
} Row;

#define ICON_PX 18          /* an item's icon, px at scale 1 */

typedef struct {
    SxWidget base;
    Row *rows;
    int n, cap;
    int selected;           /* row index, -1 none */
    int hot;                /* row under the mouse, -1 none */
} Sidebar;

static int item_height(SxApp *a)
{
    return sx_font_height(a->font) + 2 * sx_px(a, a->theme.spacing);
}

static int heading_height(SxApp *a, int first)
{
    /* a bit of air above every heading but the first */
    return sx_font_height(a->font_small) + 2 * sx_px(a, a->theme.spacing) + (first ? 0 : sx_px(a, 10));
}

/* is this heading shown: only if one of its items is */
static int heading_shown(Sidebar *b, int row)
{
    for (int i = row + 1; i < b->n && b->rows[i].id >= 0; i++)
        if (!b->rows[i].hidden)
            return 1;
    return 0;
}

static int row_shown(Sidebar *b, int i)
{
    return b->rows[i].id < 0 ? heading_shown(b, i) : !b->rows[i].hidden;
}

/* walks the shown rows from the top: their y and height */
static int row_at(SxWidget *w, int y, int *top, int *height)
{
    Sidebar *b = (Sidebar *) w;
    SxApp *a = w->win->app;
    int yy = 0, first = 1;
    for (int i = 0; i < b->n; i++) {
        if (!row_shown(b, i))
            continue;
        int h = b->rows[i].id < 0 ? heading_height(a, first) : item_height(a);
        first = 0;
        if (y >= yy && y < yy + h) {
            if (top)
                *top = yy;
            if (height)
                *height = h;
            return i;
        }
        yy += h;
    }
    return -1;
}

static void sidebar_paint(SxWidget *w, SxCanvas *c)
{
    Sidebar *b = (Sidebar *) w;
    SxApp *a = w->win->app;
    SxTheme *t = &a->theme;
    int pad = sx_px(a, t->padding), yy = w->y, first = 1;
    for (int i = 0; i < b->n; i++) {
        if (!row_shown(b, i))
            continue;
        Row *r = &b->rows[i];
        if (r->id < 0) {                    /* a heading: small, quiet, at the bottom of its space */
            int h = heading_height(a, first);
            int fh = sx_font_height(a->font_small);
            sx_text(c, a->font_small, &t->dim, w->x + pad, yy + h - fh - sx_px(a, t->spacing), r->text);
            yy += h;
            first = 0;
            continue;
        }
        first = 0;
        int h = item_height(a);
        if (i == b->selected) {
            XftColor tint;
            sx_color_mix(a, &t->sidebar, &t->accent, 14, &tint);
            sx_fill(c, &tint, w->x, yy, w->w, h);
            sx_fill(c, &t->accent, w->x, yy, sx_px(a, 3), h);
        } else if (i == b->hot && w->hover) {
            XftColor hv;
            sx_color_mix(a, &t->sidebar, &t->fg, t->hover, &hv);
            sx_fill(c, &hv, w->x, yy, w->w, h);
        }
        int tx = w->x + 2 * pad;
        if (r->icon) {                      /* its icon in front: clear when chosen or under the mouse */
            int isz = sx_px(a, ICON_PX);
            if (!r->im) {
                r->im = sx_icon_load_ours(a, r->icon, isz);
                if (!r->im)
                    r->im = sx_icon_load(a, r->icon, isz);
            }
            int lit = i == b->selected || (i == b->hot && w->hover);
            sx_image_draw_faded(c, r->im, tx, yy + (h - isz) / 2, isz, isz, lit ? 100 : 55);
            tx += isz + sx_px(a, t->spacing) + sx_px(a, 4);
        }
        sx_text(c, a->font, &t->fg, tx, yy + (h - sx_font_height(a->font)) / 2, r->text);
        if (i == b->selected && w->focus)
            sx_focus_ring(w, c, w->x + sx_px(a, 2), yy + sx_px(a, 2), w->w - sx_px(a, 4), h - sx_px(a, 4));
        yy += h;
    }
}

static void sidebar_size(SxWidget *w, int *width, int *height)
{
    Sidebar *b = (Sidebar *) w;
    SxApp *a = w->win->app;
    int widest = 0, h = 0, first = 1;
    for (int i = 0; i < b->n; i++) {
        int tw = sx_text_width(a, b->rows[i].id < 0 ? a->font_small : a->font, b->rows[i].text);
        if (tw > widest)
            widest = tw;
        if (row_shown(b, i)) {
            h += b->rows[i].id < 0 ? heading_height(a, first) : item_height(a);
            first = 0;
        }
    }
    int icons = 0;
    for (int i = 0; i < b->n; i++)
        icons |= b->rows[i].icon != NULL;
    *width = widest + 4 * sx_px(a, a->theme.padding) +
             (icons ? sx_px(a, ICON_PX) + sx_px(a, a->theme.spacing) + sx_px(a, 4) : 0);
    *height = h;
}

static void sidebar_motion(SxWidget *w, int x, int y)
{
    (void) x;
    Sidebar *b = (Sidebar *) w;
    int row = row_at(w, y, NULL, NULL);
    if (row >= 0 && b->rows[row].id < 0)
        row = -1;
    if (row != b->hot) {
        b->hot = row;
        sx_widget_redraw(w);
    }
}

static void choose(SxWidget *w, int row)
{
    Sidebar *b = (Sidebar *) w;
    if (row < 0 || row >= b->n || b->rows[row].id < 0 || b->rows[row].hidden || row == b->selected)
        return;
    b->selected = row;
    sx_widget_redraw(w);
    sx_widget_changed(w);
}

static void sidebar_press(SxWidget *w, int x, int y, int button)
{
    (void) x;
    if (button == Button1)
        choose(w, row_at(w, y, NULL, NULL));
}

/* the next shown item up or down, skipping headings */
static int step(Sidebar *b, int from, int dir)
{
    for (int i = from + dir; i >= 0 && i < b->n; i += dir)
        if (b->rows[i].id >= 0 && !b->rows[i].hidden)
            return i;
    return -1;
}

static int sidebar_key(SxWidget *w, KeySym ks, const char *text, unsigned state)
{
    (void) text; (void) state;
    Sidebar *b = (Sidebar *) w;
    int to = -1;
    if (ks == XK_Up)
        to = step(b, b->selected, -1);
    else if (ks == XK_Down)
        to = step(b, b->selected, 1);
    else if (ks == XK_Home)
        to = step(b, -1, 1);
    else if (ks == XK_End)
        to = step(b, b->n, -1);
    else
        return 0;
    if (to >= 0)
        choose(w, to);
    return 1;
}

static void sidebar_destroy(SxWidget *w)
{
    Sidebar *b = (Sidebar *) w;
    for (int i = 0; i < b->n; i++) {
        free(b->rows[i].text);
        free(b->rows[i].icon);
        sx_image_free(b->rows[i].im);
    }
    free(b->rows);
}

static const SxClass SIDEBAR = { .name = "sidebar", .paint = sidebar_paint, .size = sidebar_size,
                                 .press = sidebar_press, .motion = sidebar_motion, .key = sidebar_key,
                                 .destroy = sidebar_destroy };

SxWidget *sx_sidebar_new(SxWindow *win)
{
    Sidebar *b = calloc(1, sizeof *b);
    b->base.cls = &SIDEBAR;
    b->base.visible = b->base.focusable = 1;
    b->selected = b->hot = -1;
    sx_window_add(win, &b->base);
    return &b->base;
}

static void add_row(SxWidget *w, const char *text, int id)
{
    Sidebar *b = (Sidebar *) w;
    if (b->n == b->cap) {
        b->cap = b->cap ? 2 * b->cap : 16;
        b->rows = realloc(b->rows, b->cap * sizeof *b->rows);
    }
    b->rows[b->n++] = (Row) { strdup(text), id, 0, NULL, NULL };
    sx_widget_redraw(w);
}

void sx_sidebar_heading(SxWidget *w, const char *text)
{
    add_row(w, text, -1);
}

void sx_sidebar_item(SxWidget *w, const char *text, int id)
{
    add_row(w, text, id < 0 ? 0 : id);
}

int sx_sidebar_get(SxWidget *w)
{
    Sidebar *b = (Sidebar *) w;
    return b->selected >= 0 ? b->rows[b->selected].id : -1;
}

void sx_sidebar_set(SxWidget *w, int id)
{
    Sidebar *b = (Sidebar *) w;
    for (int i = 0; i < b->n; i++)
        if (b->rows[i].id == id) {
            b->selected = i;
            sx_widget_redraw(w);
            return;
        }
}

/* an icon in front of the item (slynx's own, else the icon theme's) */
void sx_sidebar_item_icon(SxWidget *w, int id, const char *icon)
{
    Sidebar *b = (Sidebar *) w;
    for (int i = 0; i < b->n; i++)
        if (b->rows[i].id == id) {
            free(b->rows[i].icon);
            sx_image_free(b->rows[i].im);
            b->rows[i].icon = icon ? strdup(icon) : NULL;
            b->rows[i].im = NULL;
        }
    sx_widget_redraw(w);
}

void sx_sidebar_show_item(SxWidget *w, int id, int visible)
{
    Sidebar *b = (Sidebar *) w;
    for (int i = 0; i < b->n; i++)
        if (b->rows[i].id == id && b->rows[i].hidden == visible) {
            b->rows[i].hidden = !visible;
            sx_widget_redraw(w);
        }
}
