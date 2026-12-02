/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The persona list in the bar on the left: a round portrait for each (its picture, or the first
 * letter of its name), the name beside it; the chosen one marked in the accent colour; on the row
 * under the mouse a ✎ to its window. Click: chosen; right-click: the menu (Edit, Duplicate, Delete;
 * under the rows: New). Dragged up or down: a new place (plist_on_move). The wheel scrolls when there
 * are more than fit. */
#define _GNU_SOURCE
#include "plist.h"
#include "face.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    char name[128];
    char picture[1300];
    SxImage *im;                    /* the portrait, round (made when first drawn) */
    char letter[8];
} Row;

typedef struct {
    SxWidget base;
    Row *r;
    int n, sel, hover_row, offset;
    SxImage *pen;                   /* the ✎ */
    void (*action)(SxWidget *w, int row, int action, void *data);
    void (*menu)(SxWidget *w, int row, void *data);
    void (*move)(SxWidget *w, int from, int to, void *data);
    void *action_data, *menu_data, *move_data;
    int press_row, press_y, dragging, drop_at;  /* a row held: where; moved far enough; the gap it goes in */
} PList;

static int row_h(SxApp *a) { return sx_px(a, 56); }
static int face_d(SxApp *a) { return sx_px(a, 40); }
static int pen_box(SxApp *a) { return sx_px(a, 34); }

static void clamp(PList *l)
{
    int most = l->n * row_h(l->base.win->app) - l->base.h;
    if (l->offset > most)
        l->offset = most;
    if (l->offset < 0)
        l->offset = 0;
}

static void paint(SxWidget *w, SxCanvas *c)
{
    PList *l = (PList *) w;
    SxApp *a = w->win->app;
    SxTheme *t = &a->theme;
    int rh = row_h(a), d = face_d(a), p = sx_px(a, 8);
    clamp(l);
    sx_canvas_clip(c, w->x, w->y, w->w, w->h);
    for (int i = 0; i < l->n; i++) {
        int y = w->y + i * rh - l->offset;
        if (y + rh < w->y || y > w->y + w->h)
            continue;
        Row *r = &l->r[i];
        if (i == l->sel) {
            XftColor soft;
            sx_color_mix(a, &t->sidebar, &t->accent, 18, &soft);
            sx_rrect(c, &soft, w->x, y + sx_px(a, 2), w->w, rh - sx_px(a, 4), sx_px(a, 8));
            XftColorFree(a->dpy, a->visual, a->cmap, &soft);
            sx_fill(c, &t->accent, w->x, y + sx_px(a, 8), sx_px(a, 3), rh - sx_px(a, 22));
        } else if (i == l->hover_row) {
            XftColor soft;
            sx_color_mix(a, &t->sidebar, &t->fg, 6, &soft);
            sx_rrect(c, &soft, w->x, y + sx_px(a, 2), w->w, rh - sx_px(a, 4), sx_px(a, 8));
            XftColorFree(a->dpy, a->visual, a->cmap, &soft);
        }
        int fx = w->x + p + sx_px(a, 4), fy = y + (rh - d) / 2;
        if (!r->im && *r->picture)
            r->im = face_round_image(a, r->picture, d);
        if (r->im) {
            sx_image_draw(c, r->im, fx, fy, d, d);
        } else {                    /* no picture: its first letter in a circle */
            sx_circle(c, &t->surface, fx + d / 2.0, fy + d / 2.0, d / 2.0);
            int tw = sx_text_width(a, a->font_bold, r->letter);
            sx_text(c, a->font_bold, &t->dim, fx + (d - tw) / 2, fy + (d - sx_font_height(a->font_bold)) / 2, r->letter);
        }
        int tx = fx + d + p + sx_px(a, 2), room = w->x + w->w - tx - pen_box(a) - p;
        char fit[200];
        sx_text_fit(a, a->font, r->name, room, fit, sizeof fit);
        sx_text(c, a->font, i == l->sel ? &t->fg : &t->dim, tx, y + (rh - sx_font_height(a->font)) / 2, fit);
        if (i == l->hover_row || i == l->sel) {     /* ✎: its window */
            if (!l->pen)
                l->pen = sx_icon_load(a, "document-edit", sx_px(a, 22));
            int pb = pen_box(a), px = w->x + w->w - pb - p, py = y + (rh - pb) / 2;
            if (l->pen)
                sx_image_draw(c, l->pen, px + (pb - sx_px(a, 22)) / 2, py + (pb - sx_px(a, 22)) / 2, sx_px(a, 22),
                              sx_px(a, 22));
        }
    }
    if (l->dragging) {              /* where it goes: a line in the accent */
        int ly = w->y + l->drop_at * rh - l->offset, th = sx_px(a, 3);
        sx_fill(c, &t->accent, w->x + p, ly - th / 2, w->w - 2 * p, th);
    }
    sx_canvas_unclip(c);
}

static int row_at(PList *l, int y)
{
    int i = (y + l->offset) / row_h(l->base.win->app);
    return i >= 0 && i < l->n ? i : -1;
}

static void motion(SxWidget *w, int x, int y)
{
    (void) x;
    PList *l = (PList *) w;
    int r = w->hover ? row_at(l, y) : -1;
    if (r != l->hover_row) {
        l->hover_row = r;
        sx_widget_redraw(w);
    }
}

static void press(SxWidget *w, int x, int y, int button)
{
    PList *l = (PList *) w;
    SxApp *a = w->win->app;
    int r = row_at(l, y);
    if (button == 3) {
        if (r >= 0)
            l->sel = r;
        if (l->menu)
            l->menu(w, r, l->menu_data);
        sx_widget_redraw(w);
        return;
    }
    if (button != 1 || r < 0)
        return;
    int pb = pen_box(a), px = w->w - pb - sx_px(a, 8);
    if (x >= px && x < px + pb) {   /* ✎ */
        l->sel = r;
        sx_widget_redraw(w);
        if (l->action)
            l->action(w, r, 0, l->action_data);
        return;
    }
    l->press_row = r;               /* chosen when let go without moving; moved: a new place */
    l->press_y = y;
    l->dragging = 0;
}

static void drag(SxWidget *w, int x, int y)
{
    (void) x;
    PList *l = (PList *) w;
    if (l->press_row < 0 || !l->move)
        return;
    int rh = row_h(w->win->app);
    if (!l->dragging && abs(y - l->press_y) < sx_px(w->win->app, 8))
        return;
    l->dragging = 1;
    int at = (y + l->offset + rh / 2) / rh;
    l->drop_at = at < 0 ? 0 : at > l->n ? l->n : at;
    sx_widget_redraw(w);
}

static void release(SxWidget *w, int x, int y, int inside)
{
    (void) x; (void) y;
    PList *l = (PList *) w;
    int from = l->press_row;
    l->press_row = -1;
    if (from < 0)
        return;
    if (l->dragging) {
        l->dragging = 0;
        int to = l->drop_at > from ? l->drop_at - 1 : l->drop_at;
        sx_widget_redraw(w);
        if (to != from)
            l->move(w, from, to, l->move_data);
        return;
    }
    if (!inside)
        return;
    l->sel = from;                  /* chosen (also when it was already: the chat for it shows) */
    sx_widget_redraw(w);
    sx_widget_changed(w);
}

static int scroll(SxWidget *w, int x, int y, int dir)
{
    (void) x;
    (void) y;
    PList *l = (PList *) w;
    int was = l->offset;
    l->offset += dir * row_h(w->win->app);
    clamp(l);
    sx_widget_redraw(w);
    return l->offset != was;
}

static void size(SxWidget *w, int *width, int *height)
{
    *width = sx_px(w->win->app, 260);
    *height = sx_px(w->win->app, 200);
}

static void clear_rows(PList *l)
{
    for (int i = 0; i < l->n; i++)
        if (l->r[i].im)
            sx_image_free(l->r[i].im);
    free(l->r);
    l->r = NULL;
    l->n = 0;
}

static void destroy(SxWidget *w)
{
    PList *l = (PList *) w;
    clear_rows(l);
    if (l->pen)
        sx_image_free(l->pen);
}

static const SxClass PLIST = { .name = "personas", .paint = paint, .size = size, .press = press,
                               .drag = drag, .release = release, .motion = motion, .scroll = scroll, .destroy = destroy };

SxWidget *plist_new(SxWindow *win)
{
    PList *l = calloc(1, sizeof *l);
    if (!l)
        return NULL;
    l->base.cls = &PLIST;
    l->base.visible = 1;
    l->sel = l->hover_row = l->press_row = -1;
    sx_window_add(win, &l->base);
    return &l->base;
}

void plist_set_items(SxWidget *w, const char *const *names, const char *const *pictures, int n, int selected)
{
    PList *l = (PList *) w;
    clear_rows(l);
    l->r = calloc((size_t) (n ? n : 1), sizeof *l->r);
    if (!l->r)
        return;
    l->n = n;
    for (int i = 0; i < n; i++) {
        Row *r = &l->r[i];
        snprintf(r->name, sizeof r->name, "%s", names[i]);
        snprintf(r->picture, sizeof r->picture, "%s", pictures && pictures[i] ? pictures[i] : "");
        int k = 1;
        while (names[i][0] && names[i][k] && ((unsigned char) names[i][k] & 0xc0) == 0x80 && k < 4)
            k++;
        snprintf(r->letter, sizeof r->letter, "%.*s", names[i][0] ? k : 0, names[i]);
    }
    l->sel = selected;
    l->hover_row = -1;
    sx_widget_redraw(w);
}

int plist_get(SxWidget *w) { return ((PList *) w)->sel; }

void plist_set(SxWidget *w, int selected)
{
    ((PList *) w)->sel = selected;
    sx_widget_redraw(w);
}

void plist_on_action(SxWidget *w, void (*cb)(SxWidget *w, int row, int action, void *data), void *data)
{
    ((PList *) w)->action = cb;
    ((PList *) w)->action_data = data;
}

void plist_on_move(SxWidget *w, void (*cb)(SxWidget *w, int from, int to, void *data), void *data)
{
    ((PList *) w)->move = cb;
    ((PList *) w)->move_data = data;
}

void plist_on_menu(SxWidget *w, void (*cb)(SxWidget *w, int row, void *data), void *data)
{
    ((PList *) w)->menu = cb;
    ((PList *) w)->menu_data = data;
}
