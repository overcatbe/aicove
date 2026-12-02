/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Fold: sections that open and close, one at a time, each holding items with tick boxes.
 * The open section lists its items one per row, the whole name readable; a long one scrolls
 * inside (the wheel, with a thin bar on the right), so every header stays in view. A section's own box ticks or clears all of it; it shows a dash when only
 * some are ticked. With a filter, every section with a match opens and shows only the matches.
 *
 * A click on an item's box ticks it (on_change); a click on its name selects it (on_select).
 * An item can carry a ★ (something new), shown on its section's header too; a page that wants
 * hears when a section is opened (sx_fold_on_open) and when a name is dragged out (sx_fold_on_drag). */
#include "slynx.h"
#include <X11/keysym.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *label;
    int section;
    int checked;
    int mark;                   /* ★ */
    void *data;
} Item;

typedef struct {
    char *label;
    int top;                    /* open and long: the first item shown (scrolled) */
    int max_top;                /* as far as it goes (from the last paint) */
} Section;

enum { R_HEADER, R_BOX, R_NAME, R_AREA };
typedef struct {
    int kind, index;
    int x, y, w, h;
} Rect;

typedef struct {
    SxWidget base;
    Section *sec;
    int n_sec;
    Item *it;
    int n_it;
    int open;                   /* the open section, -1 none */
    int sel;                    /* the selected item, -1 none */
    int sel_shown;              /* the selection we last scrolled into view */
    char filter[128];
    Rect *rects;                /* where things were drawn, for clicks */
    int n_rects;
    int last_changed;           /* the item (or -1 - section) whose tick changed last */
    SxCallback on_select;
    void *select_data;
    SxCallback on_open;
    void *open_data;
    SxFoldDrag on_drag;
    void *drag_data;
    int drag_item, drag_y, drag_x, dragging;    /* a name pressed (-1 none), and moved far enough */
} Fold;

/* ---- building ---- */
int sx_fold_section(SxWidget *w, const char *label)
{
    Fold *f = (Fold *) w;
    f->sec = realloc(f->sec, (f->n_sec + 1) * sizeof *f->sec);
    f->sec[f->n_sec].label = strdup(label);
    f->sec[f->n_sec].top = 0;
    sx_widget_redraw(w);
    return f->n_sec++;
}

int sx_fold_item(SxWidget *w, int section, const char *label, int checked, void *data)
{
    Fold *f = (Fold *) w;
    f->it = realloc(f->it, (f->n_it + 1) * sizeof *f->it);
    f->it[f->n_it] = (Item) { strdup(label), section, !!checked, 0, data };
    sx_widget_redraw(w);
    return f->n_it++;
}

void sx_fold_clear(SxWidget *w)
{
    Fold *f = (Fold *) w;
    for (int i = 0; i < f->n_it; i++)
        free(f->it[i].label);
    for (int i = 0; i < f->n_sec; i++)
        free(f->sec[i].label);
    free(f->it), free(f->sec);
    f->it = NULL, f->sec = NULL;
    f->n_it = f->n_sec = 0;
    f->sel = -1;
    sx_widget_redraw(w);
}

int sx_fold_checked(SxWidget *w, int item)
{
    return ((Fold *) w)->it[item].checked;
}

void sx_fold_set_checked(SxWidget *w, int item, int on)
{
    ((Fold *) w)->it[item].checked = !!on;
    sx_widget_redraw(w);
}

int sx_fold_count(SxWidget *w)
{
    return ((Fold *) w)->n_it;
}

void *sx_fold_data(SxWidget *w, int item)
{
    return ((Fold *) w)->it[item].data;
}

int sx_fold_selected(SxWidget *w)
{
    return ((Fold *) w)->sel;
}

void sx_fold_select(SxWidget *w, int item)
{
    Fold *f = (Fold *) w;
    f->sel = item;
    if (item >= 0)
        f->open = f->it[item].section;
    sx_widget_redraw(w);
}

int sx_fold_item_section(SxWidget *w, int item)
{
    return ((Fold *) w)->it[item].section;
}

void sx_fold_move(SxWidget *w, int item, int section)
{
    ((Fold *) w)->it[item].section = section;
    sx_widget_redraw(w);
}

void sx_fold_filter(SxWidget *w, const char *text)
{
    Fold *f = (Fold *) w;
    snprintf(f->filter, sizeof f->filter, "%s", text ? text : "");
    for (int s = 0; s < f->n_sec; s++)
        f->sec[s].top = 0;
    sx_widget_redraw(w);
}

void sx_fold_on_select(SxWidget *w, SxCallback cb, void *data)
{
    Fold *f = (Fold *) w;
    f->on_select = cb;
    f->select_data = data;
}

void sx_fold_set_mark(SxWidget *w, int item, int on)
{
    ((Fold *) w)->it[item].mark = !!on;
    sx_widget_redraw(w);
}

int sx_fold_marked(SxWidget *w, int item)
{
    return ((Fold *) w)->it[item].mark;
}

void sx_fold_on_open(SxWidget *w, SxCallback cb, void *data)
{
    Fold *f = (Fold *) w;
    f->on_open = cb;
    f->open_data = data;
}

int sx_fold_open_section(SxWidget *w)
{
    return ((Fold *) w)->open;
}

void sx_fold_on_drag(SxWidget *w, SxFoldDrag cb, void *data)
{
    Fold *f = (Fold *) w;
    f->on_drag = cb;
    f->drag_data = data;
}

/* ---- what shows ---- */
static int matches(Fold *f, int i)
{
    return sx_fold_contains(f->it[i].label, f->filter);
}

static int section_shows(Fold *f, int s)
{
    for (int i = 0; i < f->n_it; i++)
        if (f->it[i].section == s && matches(f, i))
            return 1;
    return !f->filter[0];
}

static int is_open(Fold *f, int s)
{
    return f->filter[0] ? section_shows(f, s) : s == f->open;
}

/* ticked: 0 none, 1 some, 2 all (of what shows) */
static int section_state(Fold *f, int s)
{
    int on = 0, n = 0;
    for (int i = 0; i < f->n_it; i++)
        if (f->it[i].section == s && matches(f, i)) {
            n++;
            on += f->it[i].checked;
        }
    return !n || !on ? 0 : on == n ? 2 : 1;
}

/* ---- drawing ---- */
static void add_rect(Fold *f, int kind, int index, int x, int y, int w, int h)
{
    f->rects = realloc(f->rects, (f->n_rects + 1) * sizeof *f->rects);
    f->rects[f->n_rects++] = (Rect) { kind, index, x, y, w, h };
}

static void tick_box(SxWidget *w, SxCanvas *c, int x, int y, int s, int state)
{
    SxApp *a = w->win->app;
    SxTheme *t = &a->theme;
    int r = sx_px(a, t->radius);
    if (state) {
        sx_rrect(c, &t->accent, x, y, s, s, r);
        double lw = s * 0.14;
        if (state == 2) {
            sx_line(c, &t->accent_text, x + s * 0.22, y + s * 0.52, x + s * 0.42, y + s * 0.72, lw);
            sx_line(c, &t->accent_text, x + s * 0.40, y + s * 0.72, x + s * 0.78, y + s * 0.30, lw);
        } else {
            sx_line(c, &t->accent_text, x + s * 0.25, y + s * 0.5, x + s * 0.75, y + s * 0.5, lw);
        }
    } else {
        sx_rrect_border(c, &t->surface, &t->border, x, y, s, s, r, sx_px(a, t->border_width));
    }
}

static void paint(SxWidget *w, SxCanvas *c)
{
    Fold *f = (Fold *) w;
    SxApp *a = w->win->app;
    SxTheme *t = &a->theme;
    f->n_rects = 0;
    int pad = sx_px(a, t->padding), gap = sx_px(a, t->spacing), box = sx_px(a, 16);
    int hh = sx_font_height(a->font) + gap + sx_px(a, 6);   /* a header */
    int ih = sx_font_height(a->font) + gap;              /* an item */
    int y = w->y, bottom = w->y + w->h;
    for (int s = 0; s < f->n_sec && y + hh <= bottom; s++) {
        if (!section_shows(f, s))
            continue;
        int open = is_open(f, s);
        /* the header: box, name, how many, and ▸ / ▾ */
        XftColor bar;
        sx_color_mix(a, &t->bg, &t->fg, open ? 6 : 3, &bar);
        sx_rrect(c, &bar, w->x, y, w->w, hh - sx_px(a, 2), sx_px(a, t->radius));
        int bx = w->x + gap, by = y + (hh - sx_px(a, 2) - box) / 2;
        tick_box(w, c, bx, by, box, section_state(f, s));
        add_rect(f, R_BOX, -1 - s, bx - gap, y, box + 2 * gap, hh);
        int on = 0, n = 0;
        for (int i = 0; i < f->n_it; i++)
            if (f->it[i].section == s)
                n++, on += f->it[i].checked;
        int marked = 0;
        for (int i = 0; i < f->n_it; i++)
            marked |= f->it[i].section == s && f->it[i].mark;
        char head[192];
        snprintf(head, sizeof head, "%s%s", marked ? "★ " : "", f->sec[s].label);
        int ty = y + (hh - sx_px(a, 2) - sx_font_height(a->font)) / 2;
        sx_text(c, a->font, &t->fg, bx + box + gap, ty, head);
        char count[32];
        snprintf(count, sizeof count, "%d / %d", on, n);
        int cw = sx_text_width(a, a->font_small, count);
        double cx = w->x + w->w - pad, cy = y + (hh - sx_px(a, 2)) / 2.0, k = sx_px(a, 4), lw = 1.5;
        sx_text(c, a->font_small, &t->dim, (int) cx - cw - 3 * (int) k,
                (int) cy - sx_font_height(a->font_small) / 2, count);
        if (open) {
            sx_line(c, &t->dim, cx - k, cy - k / 2, cx, cy + k / 2, lw);
            sx_line(c, &t->dim, cx, cy + k / 2, cx + k, cy - k / 2, lw);
        } else {
            sx_line(c, &t->dim, cx - k / 2, cy - k, cx + k / 2, cy, lw);
            sx_line(c, &t->dim, cx + k / 2, cy, cx - k / 2, cy + k, lw);
        }
        add_rect(f, R_HEADER, s, bx + box, y, w->w - box - gap, hh);
        y += hh;
        if (!open)
            continue;
        /* the items, one per row */
        int idx[1024], m = 0, sel_at = -1;
        for (int i = 0; i < f->n_it && m < 1024; i++)
            if (f->it[i].section == s && matches(f, i)) {
                if (i == f->sel)
                    sel_at = m;
                idx[m++] = i;
            }
        int colw = w->w - 2 * pad;
        /* the rows that fit, leaving room for every header still to come: all of them stay in view;
         * the rest scrolls */
        int later = 0;
        for (int s2 = s + 1; s2 < f->n_sec; s2++)
            later += section_shows(f, s2);
        int room = (bottom - y - later * hh - gap) / ih;
        if (room < 1)
            room = 1;
        int rows = m < room ? m : room;
        Section *sc = &f->sec[s];
        if (sel_at >= 0 && f->sel != f->sel_shown) {    /* a new selection: bring it into view, once */
            if (sel_at < sc->top || sel_at >= sc->top + rows)
                sc->top = sel_at - rows / 2;
            f->sel_shown = f->sel;
        }
        sc->max_top = m - rows;
        if (sc->top > m - rows)
            sc->top = m - rows;
        if (sc->top < 0)
            sc->top = 0;
        int items_bottom = y + rows * ih;
        add_rect(f, R_AREA, s, w->x, y, w->w, items_bottom - y);
        if (m > rows) {                 /* where we are: a thin bar on the right */
            int bw = sx_px(a, 3) > 2 ? sx_px(a, 3) : 2, track = items_bottom - y;
            int th = track * rows / m, tt = track * sc->top / m;
            if (th < sx_px(a, 16))
                th = sx_px(a, 16);
            if (tt + th > track)
                tt = track - th;
            sx_rrect(c, &t->border, w->x + w->w - bw - sx_px(a, 2), y, bw, track, bw / 2);
            sx_rrect(c, &t->accent, w->x + w->w - bw - sx_px(a, 2), y + tt, bw, th, bw / 2);
            colw -= bw + sx_px(a, 6);
        }
        sx_canvas_clip(c, w->x, y, w->w, items_bottom - y);
        for (int row = 0; row < rows; row++) {
            int i = idx[sc->top + row];
            int ix = w->x + pad, iy = y + row * ih;
            if (i == f->sel) {
                XftColor tint;
                sx_color_mix(a, &t->bg, &t->accent, 18, &tint);
                sx_rrect(c, &tint, ix - gap / 2, iy, colw - gap, ih, sx_px(a, t->radius));
            }
            tick_box(w, c, ix, iy + (ih - box) / 2, box, f->it[i].checked ? 2 : 0);
            add_rect(f, R_BOX, i, ix - gap / 2, iy, box + gap, ih);
            sx_canvas_clip(c, ix + box + gap, iy, colw - box - 2 * gap, ih);
            char name[300];
            snprintf(name, sizeof name, "%s%s", f->it[i].mark ? "★ " : "", f->it[i].label);
            sx_text(c, a->font, &t->fg, ix + box + gap, iy + (ih - sx_font_height(a->font)) / 2, name);
            sx_canvas_unclip(c);
            add_rect(f, R_NAME, i, ix + box + gap / 2, iy, colw - box - gap, ih);
            if (i != f->sel && row < rows - 1) {    /* a line between the items */
                XftColor line;
                sx_rule_color(a, &line);
                sx_fill(c, &line, ix, iy + ih - 1, colw - gap, 1);
            }
        }
        sx_canvas_unclip(c);
        y += rows * ih + gap;
    }
}

/* ---- the mouse and the keys ---- */
static void toggle_section(Fold *f, int s)
{
    int to = section_state(f, s) != 2;
    for (int i = 0; i < f->n_it; i++)
        if (f->it[i].section == s && matches(f, i))
            f->it[i].checked = to;
    f->last_changed = -1 - s;
    sx_widget_changed(&f->base);
}

/* the wheel over an open section's items: they scroll, as long as they can */
static int fold_scroll(SxWidget *w, int x, int y, int dir)
{
    Fold *f = (Fold *) w;
    x += w->x, y += w->y;
    for (int r = 0; r < f->n_rects; r++) {
        Rect *q = &f->rects[r];
        if (q->kind != R_AREA || x < q->x || y < q->y || x >= q->x + q->w || y >= q->y + q->h)
            continue;
        Section *sc = &f->sec[q->index];
        if ((dir < 0 && sc->top <= 0) || (dir > 0 && sc->top >= sc->max_top))
            return 0;
        sc->top += 3 * dir;             /* paint keeps it in range */
        return 1;
    }
    return 0;
}

static void press(SxWidget *w, int x, int y, int button)
{
    Fold *f = (Fold *) w;
    x += w->x, y += w->y;
    if (button != Button1)
        return;
    for (int r = 0; r < f->n_rects; r++) {
        Rect *q = &f->rects[r];
        if (x < q->x || y < q->y || x >= q->x + q->w || y >= q->y + q->h)
            continue;
        if (q->kind == R_AREA)
            continue;                   /* the area behind the items: a click there is for them */
        if (q->kind == R_HEADER) {
            f->open = f->open == q->index ? -1 : q->index;    /* one open at a time */
            f->sec[q->index].top = 0;
            if (f->open >= 0 && f->on_open)
                f->on_open(w, f->open_data);
        } else if (q->kind == R_BOX && q->index < 0) {
            toggle_section(f, -1 - q->index);
        } else if (q->kind == R_BOX) {
            f->it[q->index].checked = !f->it[q->index].checked;
            f->last_changed = q->index;
            sx_widget_changed(w);
        } else {
            f->sel = q->index;
            f->drag_item = q->index;    /* maybe the start of a drag (sx_fold_on_drag) */
            f->drag_x = x, f->drag_y = y;
            f->dragging = 0;
            if (f->on_select)
                f->on_select(w, f->select_data);
        }
        sx_widget_redraw(w);
        return;
    }
}

/* a name pressed and moved: dragged out, if the page wants that (sx_fold_on_drag) */
static void drag(SxWidget *w, int x, int y)
{
    Fold *f = (Fold *) w;
    if (!f->on_drag || f->drag_item < 0)
        return;
    x += w->x, y += w->y;
    int far = sx_px(w->win->app, 6);
    if (!f->dragging && abs(x - f->drag_x) < far && abs(y - f->drag_y) < far)
        return;
    f->dragging = 1;
    f->on_drag(w, f->drag_item, x, y, 0, f->drag_data);
}

static void release(SxWidget *w, int x, int y, int inside)
{
    (void) inside;
    Fold *f = (Fold *) w;
    int item = f->drag_item, was = f->dragging;
    f->drag_item = -1;
    f->dragging = 0;
    if (was && f->on_drag)
        f->on_drag(w, item, x + w->x, y + w->y, 1, f->drag_data);
}

/* ↑ ↓ move through the shown items, Space ticks, Enter opens / closes the selected one's section */
static int key(SxWidget *w, KeySym ks, const char *text, unsigned state)
{
    (void) text; (void) state;
    Fold *f = (Fold *) w;
    if (ks == XK_space && f->sel >= 0) {
        f->it[f->sel].checked = !f->it[f->sel].checked;
        f->last_changed = f->sel;
        sx_widget_changed(w);
        sx_widget_redraw(w);
        return 1;
    }
    if (ks != XK_Up && ks != XK_Down)
        return 0;
    int vis[2048], n = 0;
    for (int s = 0; s < f->n_sec; s++)
        if (is_open(f, s))
            for (int i = 0; i < f->n_it && n < 2048; i++)
                if (f->it[i].section == s && matches(f, i))
                    vis[n++] = i;
    if (!n)
        return 1;
    int at = -1;
    for (int k = 0; k < n; k++)
        if (vis[k] == f->sel)
            at = k;
    at = ks == XK_Down ? (at + 1 < n ? at + 1 : n - 1) : (at > 0 ? at - 1 : 0);
    f->sel = vis[at];
    if (f->on_select)
        f->on_select(w, f->select_data);
    sx_widget_redraw(w);
    return 1;
}

static void destroy(SxWidget *w)
{
    sx_fold_clear(w);
    free(((Fold *) w)->rects);
}

static const SxClass FOLD = { .name = "fold", .paint = paint, .press = press, .drag = drag, .release = release,
                              .key = key, .destroy = destroy, .scroll = fold_scroll, .swipe = 1 };

SxWidget *sx_fold_new(SxWindow *win)
{
    Fold *f = calloc(1, sizeof *f);
    f->base.cls = &FOLD;
    f->base.visible = f->base.focusable = 1;
    f->open = -1;
    f->sel = -1;
    f->drag_item = -1;
    sx_window_add(win, &f->base);
    return &f->base;
}

int sx_fold_last_changed(SxWidget *w)
{
    return ((Fold *) w)->last_changed;
}
