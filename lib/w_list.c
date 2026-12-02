/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Choosing one of several: the list (a sidebar, for example) and the dropdown, whose open part is
 * a list in a popup window. */
#include "slynx.h"
#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


/* ---- list ------------------------------------------------------------------------------- */
#define LIST_MAX_ACTS 6
#define LIST_ACT_PX 22          /* a row icon, px at scale 1 (16 was hard to read) */
typedef struct {
    SxWidget base;
    char **items;
    int n, selected;
    int hot;                /* the row under the mouse, -1 for none */
    int choose_only;        /* in a dropdown: arrows only move, Enter or a click chooses */
    int floating;           /* lies over other widgets (search hits): paints its own background */
    SxWidget *owner;        /* the field it belongs to */
    int top;                /* the first row shown: more rows than fit, it scrolls */
    int follow_later;       /* the chosen row to be brought into view once it has a size */
    int col_w[12], n_cols;  /* rows with tabs: columns, each as wide as its widest entry (measured on paint) */
    int cols_measured;
    void (*on_menu)(SxWidget *w, int row, void *data);  /* a right click: on which row (-1: under them) */
    void *menu_data;
    /* row icons (sx_list_row_actions): per row, at its right end */
    struct RowActs {
        char *icon[LIST_MAX_ACTS], *tip[LIST_MAX_ACTS];
        int n;
    } *acts;                /* l->n of them, or NULL */
    SxListAction on_action;
    void *action_data;
    int hot_act;            /* the icon under the mouse in the hot row, -1 none */
    struct {
        char name[64];
        int size;
        SxImage *im;
    } icons[16];            /* loaded once */
    int n_icons;
} List;

/* a row's text with tabs between its columns: each part drawn at its column's left edge, cut to
 * its width if the list is too narrow; the last column gets the rest */
static void draw_columns(List *l, SxCanvas *c, const XftColor *col, int x, int ty, int width, const char *s)
{
    SxApp *a = l->base.win->app;
    int gap = sx_px(a, 24), cx = x, k = 0;
    while (*s) {
        const char *tab = strchr(s, '\t');
        int n = tab ? (int) (tab - s) : (int) strlen(s);
        int cw = tab && k < l->n_cols ? l->col_w[k] : x + width - cx;
        if (cx < x + width) {
            sx_canvas_clip(c, cx, ty - sx_px(a, 4), cw > x + width - cx ? x + width - cx : cw,
                           sx_font_height(a->font) + sx_px(a, 8));
            sx_text_draw(c, a->font, col, cx, ty, s, n);
            sx_canvas_unclip(c);
        }
        if (!tab)
            break;
        cx += cw + gap;
        s = tab + 1;
        k++;
    }
}

/* the columns' widths: the widest entry of each, over every row */
static void measure_columns(List *l)
{
    SxApp *a = l->base.win->app;
    l->n_cols = 0;
    memset(l->col_w, 0, sizeof l->col_w);
    for (int i = 0; i < l->n; i++) {
        const char *s = l->items[i];
        int k = 0;
        for (const char *tab; (tab = strchr(s, '\t')) && k < 12; s = tab + 1, k++) {
            int w = sx_text_measure(a, a->font, s, (int) (tab - s));
            if (w > l->col_w[k])
                l->col_w[k] = w;
            if (k + 1 > l->n_cols)
                l->n_cols = k + 1;
        }
    }
    l->cols_measured = 1;
}

static int row_height(SxApp *a)
{
    return sx_font_height(a->font) + 2 * sx_px(a, a->theme.spacing);
}

/* ---- row icons ---- */
static int act_slot(SxApp *a)           /* one icon with room around it */
{
    return sx_px(a, LIST_ACT_PX) + 2 * sx_px(a, a->theme.spacing);
}

static int acts_reserved(List *l)       /* the same width on every row, so the columns line up */
{
    int most = 0;
    for (int i = 0; l->acts && i < l->n; i++)
        if (l->acts[i].n > most)
            most = l->acts[i].n;
    return most ? most * act_slot(l->base.win->app) + sx_px(l->base.win->app, 4) : 0;
}

static int bar_w(List *l)
{
    SxWidget *w = &l->base;
    return l->n * row_height(w->win->app) > w->h ? sx_px(w->win->app, 6) : 0;
}

/* the box of row i's icon k, in the window */
static void act_box(List *l, int i, int k, int *x, int *y, int *bw, int *bh)
{
    SxWidget *w = &l->base;
    SxApp *a = w->win->app;
    int slot = act_slot(a), n = l->acts[i].n, rh = row_height(a);
    *x = w->x + w->w - sx_px(a, 4) - bar_w(l) - (n - k) * slot;
    *y = w->y + (i - l->top) * rh;
    *bw = slot;
    *bh = rh;
}

static int act_at(List *l, int row, int x, int y)  /* x, y in the window; the icon there, -1 none */
{
    if (!l->acts || row < 0 || row >= l->n)
        return -1;
    for (int k = 0; k < l->acts[row].n; k++) {
        int bx, by, bw, bh;
        act_box(l, row, k, &bx, &by, &bw, &bh);
        if (x >= bx && x < bx + bw && y >= by && y < by + bh)
            return k;
    }
    return -1;
}

static SxImage *act_icon(List *l, const char *name, int size)
{
    for (int i = 0; i < l->n_icons; i++)
        if (l->icons[i].size == size && !strcmp(l->icons[i].name, name))
            return l->icons[i].im;
    SxApp *a = l->base.win->app;
    SxImage *im = sx_icon_load_ours(a, name, size);
    if (!im)
        im = sx_icon_load(a, name, size);
    if (l->n_icons < 16) {
        snprintf(l->icons[l->n_icons].name, sizeof l->icons[0].name, "%s", name);
        l->icons[l->n_icons].size = size;
        l->icons[l->n_icons++].im = im;
    }
    return im;
}

static void acts_free(List *l)
{
    for (int i = 0; l->acts && i < l->n; i++)
        for (int k = 0; k < l->acts[i].n; k++)
            free(l->acts[i].icon[k]), free(l->acts[i].tip[k]);
    free(l->acts);
    l->acts = NULL;
}

void sx_list_on_action(SxWidget *w, SxListAction cb, void *data)
{
    List *l = (List *) w;
    l->on_action = cb;
    l->action_data = data;
}

void sx_list_row_actions(SxWidget *w, int row, const char *const *icons, const char *const *tips, int n)
{
    List *l = (List *) w;
    if (row < 0 || row >= l->n)
        return;
    if (!l->acts)
        l->acts = calloc((size_t) l->n, sizeof *l->acts);
    struct RowActs *r = &l->acts[row];
    for (int k = 0; k < r->n; k++)
        free(r->icon[k]), free(r->tip[k]);
    r->n = n < LIST_MAX_ACTS ? n : LIST_MAX_ACTS;
    for (int k = 0; k < r->n; k++) {
        r->icon[k] = strdup(icons[k]);
        r->tip[k] = strdup(tips && tips[k] ? sx_tr(tips[k]) : "");
    }
    sx_widget_redraw(w);
}

static int rows_shown(List *l)
{
    int rh = row_height(l->base.win->app), n = l->base.h / rh;
    return n > 0 ? n : 1;
}

static void keep_top(List *l)       /* top inside what can be shown */
{
    int max = l->n - rows_shown(l);
    if (l->top > max)
        l->top = max;
    if (l->top < 0)
        l->top = 0;
}

static void follow(List *l)         /* the chosen row in view */
{
    if (l->selected >= 0) {
        if (l->selected < l->top)
            l->top = l->selected;
        if (l->selected >= l->top + rows_shown(l))
            l->top = l->selected - rows_shown(l) + 1;
    }
    keep_top(l);
}

static void list_paint(SxWidget *w, SxCanvas *c)
{
    List *l = (List *) w;
    SxApp *a = w->win->app;
    SxTheme *t = &a->theme;
    int rh = row_height(a), pad = sx_px(a, a->theme.padding);
    if (l->floating && w->win->focus != w && w->win->focus != l->owner) {
        w->visible = 0;     /* the keyboard went elsewhere: so do we (we're being painted, no redraw needed) */
        return;
    }
    if (l->floating && l->owner) {
        /* right under the field, wherever the field is now (the page may have moved or scrolled) */
        SxWidget *o = l->owner;
        w->x = o->x, w->y = o->y + o->h, w->w = o->w, w->h = l->n * rh;
    }
    if (l->floating)
        sx_rrect_border(c, &t->sidebar, &t->border, w->x, w->y, w->w, w->h, sx_px(a, t->radius), 1);
    if (l->follow_later && w->h > 0) {  /* now it has a size: the chosen row in view */
        l->follow_later = 0;
        follow(l);
    }
    keep_top(l);
    int more = l->n * rh > w->h, bar = more ? sx_px(a, 6) : 0, acts = acts_reserved(l);
    sx_canvas_clip(c, w->x, w->y, w->w, w->h);
    for (int i = l->top; i < l->n; i++) {
        int y = w->y + (i - l->top) * rh;
        if (y >= w->y + w->h)
            break;
        const XftColor *text = &t->fg;
        if (i == l->selected) {
            /* the chosen row: a quiet accent tint and a bar on the left */
            XftColor tint;
            sx_color_mix(a, &t->sidebar, &t->accent, 14, &tint);
            sx_fill(c, &tint, w->x, y, w->w, rh);
            sx_fill(c, &t->accent, w->x, y, sx_px(a, 3), rh);
        } else if (i == l->hot && w->hover) {
            XftColor h;
            sx_color_mix(a, &t->sidebar, &t->fg, t->hover, &h);
            sx_fill(c, &h, w->x, y, w->w, rh);
        }
        if (strchr(l->items[i], '\t')) {
            if (!l->cols_measured)
                measure_columns(l);
            draw_columns(l, c, w->disabled ? &t->disabled : text, w->x + pad, y + (rh - sx_font_height(a->font)) / 2,
                         w->w - 2 * pad - bar - acts, l->items[i]);
        } else {
            sx_text(c, a->font, w->disabled ? &t->disabled : text, w->x + pad, y + (rh - sx_font_height(a->font)) / 2,
                    l->items[i]);
        }
        if (l->acts && l->acts[i].n) {  /* its icons: quiet, clear on the row under the mouse */
            int on_row = (i == l->hot && w->hover) || i == l->selected, isz = sx_px(a, LIST_ACT_PX);
            for (int k = 0; k < l->acts[i].n; k++) {
                int bx, by, bw, bh;
                act_box(l, i, k, &bx, &by, &bw, &bh);
                if (i == l->hot && k == l->hot_act && w->hover) {
                    XftColor h;
                    sx_color_mix(a, &t->sidebar, &t->fg, 2 * t->hover, &h);
                    sx_rrect(c, &h, bx + sx_px(a, 2), by + sx_px(a, 2), bw - sx_px(a, 4), bh - sx_px(a, 4),
                             sx_px(a, t->radius));
                }
                SxImage *im = act_icon(l, l->acts[i].icon[k], isz);
                sx_image_draw_faded(c, im, bx + (bw - isz) / 2, by + (bh - isz) / 2, isz, isz,
                                    w->disabled ? 25 : on_row ? 100 : 40);
            }
        }
        if (!l->floating && i != l->selected) {     /* a line under each row: where one ends */
            XftColor line;
            sx_rule_color(a, &line);
            sx_fill(c, &line, w->x + pad / 2, y + rh - 1, w->w - pad - bar, 1);
        }
    }
    if (w->focus && l->selected >= l->top && l->selected < l->top + rows_shown(l))
        sx_focus_ring(w, c, w->x + sx_px(a, 2), w->y + (l->selected - l->top) * rh + sx_px(a, 2),
                      w->w - sx_px(a, 4) - bar, rh - sx_px(a, 4));
    sx_canvas_unclip(c);
    if (more) {                     /* where we are in it: a thin bar on the right */
        int track = w->h, bh = track * rows_shown(l) / l->n, by = track * l->top / l->n;
        if (bh < sx_px(a, 16))
            bh = sx_px(a, 16);
        if (by + bh > track)
            by = track - bh;
        sx_fill(c, &t->dim, w->x + w->w - sx_px(a, 4), w->y + by, sx_px(a, 3), bh);
    }
}

static int list_scroll(SxWidget *w, int x, int y, int dir)
{
    (void) x; (void) y;
    List *l = (List *) w;
    int was = l->top;
    l->top += 3 * dir;
    keep_top(l);
    if (l->top == was)
        return 0;
    sx_widget_redraw(w);
    return 1;
}

static void list_size(SxWidget *w, int *width, int *height)
{
    List *l = (List *) w;
    SxApp *a = w->win->app;
    int widest = 0;
    for (int i = 0; i < l->n; i++) {
        int tw = sx_text_width(a, a->font, l->items[i]);
        if (tw > widest)
            widest = tw;
    }
    *width = widest + 2 * sx_px(a, a->theme.padding) + acts_reserved(l);
    *height = l->n * row_height(a);
}

static void list_motion(SxWidget *w, int x, int y)
{
    List *l = (List *) w;
    int row = l->top + y / row_height(w->win->app);
    int act = act_at(l, row < l->n ? row : -1, x + w->x, y + w->y);
    if (row != l->hot || act != l->hot_act) {
        l->hot = row < l->n ? row : -1;
        l->hot_act = act;
        if (act >= 0) {                 /* what the icon does, once the mouse rests on it */
            int bx, by, bw, bh;
            act_box(l, row, act, &bx, &by, &bw, &bh);
            sx_tip(w, bx, by, bw, bh, l->acts[row].tip[act]);
        } else {
            sx_tip_forget(w);
        }
        sx_widget_redraw(w);
    }
}

static void list_choose(SxWidget *w, int row, int tell)
{
    List *l = (List *) w;
    if (row < 0 || row >= l->n)
        return;
    int changed = row != l->selected;
    l->selected = row;
    follow(l);
    sx_widget_redraw(w);
    if (tell && (changed || l->choose_only))
        sx_widget_changed(w);
}

static void list_press(SxWidget *w, int x, int y, int button)
{
    List *l = (List *) w;
    int row = l->top + y / row_height(w->win->app);
    int act = button == Button1 ? act_at(l, row, x + w->x, y + w->y) : -1;
    sx_tip_forget(w);
    if (act >= 0) {                     /* a row's icon: the row chosen quietly, then its action */
        l->selected = row;
        sx_widget_redraw(w);
        if (l->on_action)
            l->on_action(w, row, act, l->action_data);
        return;
    }
    if (button == Button1)
        list_choose(w, row, 1);
    else if (button == Button3 && l->on_menu) {   /* picked quietly (no on_change), then asked */
        if (row >= 0 && row < l->n) {
            l->selected = row;
            sx_widget_redraw(w);
        } else {
            row = -1;
        }
        l->on_menu(w, row, l->menu_data);
    }
}

static int list_key(SxWidget *w, KeySym ks, const char *text, unsigned state)
{
    (void) text; (void) state;
    List *l = (List *) w;
    int tell = !l->choose_only;
    switch (ks) {
    case XK_Up: list_choose(w, l->selected > 0 ? l->selected - 1 : 0, tell); return 1;
    case XK_Down: list_choose(w, l->selected + 1 < l->n ? l->selected + 1 : l->n - 1, tell); return 1;
    case XK_Home: list_choose(w, 0, tell); return 1;
    case XK_End: list_choose(w, l->n - 1, tell); return 1;
    case XK_Page_Up: list_choose(w, l->selected - rows_shown(l) > 0 ? l->selected - rows_shown(l) : 0, tell); return 1;
    case XK_Page_Down:
        list_choose(w, l->selected + rows_shown(l) < l->n ? l->selected + rows_shown(l) : l->n - 1, tell);
        return 1;
    case XK_Return: case XK_KP_Enter: case XK_space:
        if (l->choose_only) {
            sx_widget_changed(w);
            return 1;
        }
        return 0;
    }
    return 0;
}

static void list_destroy(SxWidget *w)
{
    List *l = (List *) w;
    acts_free(l);
    for (int i = 0; i < l->n_icons; i++)
        sx_image_free(l->icons[i].im);
    for (int i = 0; i < l->n; i++)
        free(l->items[i]);
    free(l->items);
}

static const SxClass LIST = { .name = "list", .paint = list_paint, .size = list_size, .press = list_press,
                              .motion = list_motion, .key = list_key, .destroy = list_destroy,
                              .scroll = list_scroll, .swipe = 1 };

SxWidget *sx_list_new(SxWindow *win, const char *const *items, int n, int selected)
{
    List *l = calloc(1, sizeof *l);
    l->base.cls = &LIST;
    l->base.visible = l->base.focusable = 1;
    l->items = calloc(n > 0 ? n : 1, sizeof *l->items);
    for (int i = 0; i < n; i++)
        l->items[i] = strdup(items[i]);
    l->n = n;
    l->selected = selected;
    l->hot = l->hot_act = -1;
    l->follow_later = selected >= 0;    /* the chosen one in view, once it has a size */
    sx_window_add(win, &l->base);
    return &l->base;
}

/* new rows (search hits, for example); selected -1: none, so a click on any row is a change */
void sx_list_set_items(SxWidget *w, const char *const *items, int n, int selected)
{
    List *l = (List *) w;
    acts_free(l);                       /* new rows: their icons are set anew */
    for (int i = 0; i < l->n; i++)
        free(l->items[i]);
    free(l->items);
    l->items = calloc(n > 0 ? n : 1, sizeof *l->items);
    for (int i = 0; i < n; i++)
        l->items[i] = strdup(items[i]);
    l->n = n;
    l->selected = selected;
    if (l->hot >= n)                    /* a list refreshed every few seconds keeps the mouse's row */
        l->hot = l->hot_act = -1;
    l->cols_measured = 0;           /* the columns' widths: measured anew on the next paint */
    if (selected < 0)
        l->top = 0;                     /* a new list: from its start */
    else if (l->base.h > 0)
        follow(l);
    else
        l->follow_later = 1;
    sx_widget_redraw(w);
}

void sx_list_floating(SxWidget *w, SxWidget *owner)
{
    ((List *) w)->floating = 1;
    ((List *) w)->owner = owner;
    w->above = 1;                   /* over the page, scrolled or not */
    sx_widget_redraw(w);
}

int sx_list_get(SxWidget *w)
{
    return ((List *) w)->selected;
}

void sx_list_set(SxWidget *w, int selected)
{
    list_choose(w, selected, 0);
}

/* ---- dropdown --------------------------------------------------------------------------- */
typedef struct {
    SxWidget base;
    char **items;
    int n, selected;
    SxWindow *popup;
} Dropdown;

static void dropdown_paint(SxWidget *w, SxCanvas *c)
{
    Dropdown *d = (Dropdown *) w;
    SxApp *a = w->win->app;
    SxTheme *t = &a->theme;
    XftColor fill;
    sx_state_color(w, &t->surface, &fill);
    sx_rrect_border(c, &fill, &t->border, w->x, w->y, w->w, w->h, sx_px(a, t->radius), sx_px(a, t->border_width));
    int pad = sx_px(a, t->padding);
    double s = sx_px(a, 4), cx = w->x + w->w - pad - s, cy = w->y + w->h / 2.0;
    if (d->selected >= 0 && d->selected < d->n) {   /* cut short with … before the chevron */
        char shown[512];
        sx_text_fit(a, a->font, d->items[d->selected], (int) (cx - s) - sx_px(a, 6) - (w->x + pad), shown,
                    sizeof shown);
        sx_text(c, a->font, w->disabled ? &t->disabled : &t->fg, w->x + pad,
                w->y + (w->h - sx_font_height(a->font)) / 2, shown);
    }
    /* the chevron ▾ as two strokes */
    double lw = sx_px(a, 1) > 0 ? 1.5 * sx_px(a, 1) : 1.5;
    sx_line(c, &t->dim, cx - s, cy - s / 2, cx, cy + s / 2, lw);
    sx_line(c, &t->dim, cx, cy + s / 2, cx + s, cy - s / 2, lw);
    sx_focus_ring(w, c, w->x, w->y, w->w, w->h);
}

static void dropdown_size(SxWidget *w, int *width, int *height)
{
    Dropdown *d = (Dropdown *) w;
    SxApp *a = w->win->app;
    int widest = 0;
    for (int i = 0; i < d->n; i++) {
        int tw = sx_text_width(a, a->font, d->items[i]);
        if (tw > widest)
            widest = tw;
    }
    *width = widest + 3 * sx_px(a, a->theme.padding) + sx_px(a, 8);
    *height = sx_control_height(a);
}

/* the popup: a list with a thin border around it */
static void popup_paint(SxWindow *pw, SxCanvas *c, void *data)
{
    (void) data;
    SxTheme *t = &pw->app->theme;
    sx_fill(c, &t->border, 0, 0, pw->w, pw->h);
    sx_fill(c, &t->sidebar, 1, 1, pw->w - 2, pw->h - 2);
}

static void popup_layout(SxWindow *pw, void *data)
{
    (void) data;
    if (pw->n_widgets)
        sx_widget_place(pw->widgets[0], 1, 1, pw->w - 2, pw->h - 2);
}

static void popup_chosen(SxWidget *list, void *data)
{
    Dropdown *d = data;
    d->selected = sx_list_get(list);
    sx_window_close(list->win);         /* gone after this event; popup_closed then forgets it */
    sx_widget_redraw(&d->base);
    sx_widget_changed(&d->base);
}

static void popup_closed(SxWindow *pw, void *data)
{
    (void) pw;
    ((Dropdown *) data)->popup = NULL;
}

static void dropdown_open(SxWidget *w)
{
    Dropdown *d = (Dropdown *) w;
    SxApp *a = w->win->app;
    if (d->popup || !d->n)
        return;
    int rx, ry;
    Window child;
    XTranslateCoordinates(a->dpy, w->win->win, a->root, w->x, w->y + w->h + sx_px(a, 2), &rx, &ry, &child);
    /* as tall as its items, but never past the screen: below the field if there's room, else
     * above it, else as much as fits (the list scrolls) */
    int h = d->n * row_height(a) + 2, sh = DisplayHeight(a->dpy, a->screen), gap = sx_px(a, 8);
    int below = sh - ry - gap, above = ry - w->h - sx_px(a, 2) - gap;
    if (h > below && above > below) {
        if (h > above)
            h = above;
        ry = ry - w->h - sx_px(a, 4) - h;   /* over the field */
    } else if (h > below) {
        h = below;
    }
    if (h < row_height(a) * 3)
        h = row_height(a) * 3;
    d->popup = sx_popup_new(a, rx, ry, w->w, h, popup_paint, NULL, d);
    if (!d->popup)
        return;
    SxWidget *list = sx_list_new(d->popup, (const char *const *) d->items, d->n, d->selected);
    ((List *) list)->choose_only = 1;
    sx_widget_on_change(list, popup_chosen, d);
    d->popup->layout = popup_layout;
    d->popup->on_destroy = popup_closed;
    sx_window_relayout(d->popup);
    sx_window_focus(d->popup, list);
}

static void dropdown_press(SxWidget *w, int x, int y, int button)
{
    (void) x; (void) y;
    if (button != Button1)
        return;
    /* the popup takes the mouse from here on; this window won't see the release */
    w->win->grab = NULL;
    w->pressed = 0;
    dropdown_open(w);
}

static int dropdown_key(SxWidget *w, KeySym ks, const char *text, unsigned state)
{
    (void) text; (void) state;
    if (ks == XK_space || ks == XK_Return || ks == XK_KP_Enter || ks == XK_Down) {
        dropdown_open(w);
        return 1;
    }
    return 0;
}

static void dropdown_destroy(SxWidget *w)
{
    Dropdown *d = (Dropdown *) w;
    if (d->popup) {
        d->popup->on_destroy = NULL;    /* we're going first: it mustn't write back to us */
        sx_window_close(d->popup);
    }
    for (int i = 0; i < d->n; i++)
        free(d->items[i]);
    free(d->items);
}

static const SxClass DROPDOWN = { .name = "dropdown", .paint = dropdown_paint, .size = dropdown_size,
                                  .press = dropdown_press, .key = dropdown_key, .destroy = dropdown_destroy };

SxWidget *sx_dropdown_new(SxWindow *win, const char *const *items, int n, int selected)
{
    Dropdown *d = calloc(1, sizeof *d);
    d->base.cls = &DROPDOWN;
    d->base.visible = d->base.focusable = 1;
    d->items = calloc(n > 0 ? n : 1, sizeof *d->items);
    for (int i = 0; i < n; i++)
        d->items[i] = strdup(sx_tr(items[i]));   /* choices; a device's name has no translation: as it is */
    d->n = n;
    d->selected = selected;
    sx_window_add(win, &d->base);
    return &d->base;
}

int sx_dropdown_get(SxWidget *w)
{
    return ((Dropdown *) w)->selected;
}

void sx_dropdown_set_items(SxWidget *w, const char *const *items, int n, int selected)
{
    Dropdown *d = (Dropdown *) w;
    for (int i = 0; i < d->n; i++)
        free(d->items[i]);
    free(d->items);
    d->items = calloc(n > 0 ? n : 1, sizeof *d->items);
    for (int i = 0; i < n; i++)
        d->items[i] = strdup(sx_tr(items[i]));
    d->n = n;
    d->selected = selected < n ? selected : 0;
    sx_widget_redraw(w);
}

void sx_dropdown_set(SxWidget *w, int selected)
{
    Dropdown *d = (Dropdown *) w;
    if (selected >= 0 && selected < d->n)
        d->selected = selected;
    sx_widget_redraw(w);
}

void sx_list_on_menu(SxWidget *w, void (*cb)(SxWidget *w, int row, void *data), void *data)
{
    ((List *) w)->on_menu = cb;
    ((List *) w)->menu_data = data;
}
