/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Menus: a list of items in a popup window, with submenus that open beside it.
 *
 * The first menu takes the mouse and the keyboard (a grab) but lets its submenus have their own
 * events. A click anywhere outside all of them closes everything. Choosing an item closes
 * everything first and then calls its action, so the action may open windows of its own. */
#include "slynx.h"
#include <X11/keysym.h>
#include <stdlib.h>
#include <string.h>

enum { IT_ITEM, IT_CHECK, IT_SUB, IT_SEP };

typedef struct {
    int kind;
    char *label;
    int on;                     /* a check item's tick */
    SxMenu *sub;
    SxMenuAction act;
    void *data;
    int off;                    /* greyed out: shown, can't be chosen */
} Item;

struct SxMenu {
    SxApp *app;
    Item *items;
    int n, cap;
    SxMenu *parent, *child;     /* while open: the one we came from, the one opened from us */
    SxWindow *win;
    SxWidget *view;             /* the one widget in it (its data: this menu) */
    int x, y;                   /* where it is on the screen */
    int hot;                    /* the item under the mouse or picked with the keys, -1 none */
    Time opened;
    void (*on_done)(SxMenu *m, void *data);
    void *done_data;
};

/* ---- building ---- */
SxMenu *sx_menu_new(SxApp *app)
{
    SxMenu *m = calloc(1, sizeof *m);
    m->app = app;
    m->hot = -1;
    return m;
}

static Item *add(SxMenu *m, int kind, const char *label)
{
    if (m->n == m->cap) {
        m->cap = m->cap ? 2 * m->cap : 16;
        m->items = realloc(m->items, m->cap * sizeof *m->items);
    }
    Item *it = &m->items[m->n++];
    memset(it, 0, sizeof *it);
    it->kind = kind;
    it->label = strdup(label ? label : "");
    return it;
}

void sx_menu_add(SxMenu *m, const char *label, SxMenuAction act, void *data)
{
    Item *it = add(m, IT_ITEM, label);
    it->act = act;
    it->data = data;
}

void sx_menu_add_check(SxMenu *m, const char *label, int on, SxMenuAction act, void *data)
{
    Item *it = add(m, IT_CHECK, label);
    it->on = on;
    it->act = act;
    it->data = data;
}

void sx_menu_add_sub(SxMenu *m, const char *label, SxMenu *sub)
{
    add(m, IT_SUB, label)->sub = sub;
    sub->parent = NULL;         /* set when it opens */
}

void sx_menu_add_separator(SxMenu *m)
{
    if (m->n && m->items[m->n - 1].kind != IT_SEP)
        add(m, IT_SEP, NULL);
}

void sx_menu_disable(SxMenu *m, int item)
{
    if (item >= 0 && item < m->n)
        m->items[item].off = 1;
}

int sx_menu_count(SxMenu *m)
{
    return m->n;
}

void sx_menu_free(SxMenu *m)
{
    if (!m)
        return;
    for (int i = 0; i < m->n; i++) {
        free(m->items[i].label);
        if (m->items[i].kind == IT_SUB)
            sx_menu_free(m->items[i].sub);
    }
    free(m->items);
    free(m);
}

void sx_menu_on_done(SxMenu *m, void (*done)(SxMenu *m, void *data), void *data)
{
    m->on_done = done;
    m->done_data = data;
}

/* ---- sizes ---- */
static int item_h(SxApp *a)
{
    return sx_font_height(a->font) + 2 * sx_px(a, 5);
}

static int sep_h(SxApp *a)
{
    return 2 * sx_px(a, 4) + 1;
}

static int has_checks(SxMenu *m)
{
    for (int i = 0; i < m->n; i++)
        if (m->items[i].kind == IT_CHECK)
            return 1;
    return 0;
}

static int gutter(SxMenu *m)
{
    SxApp *a = m->app;
    return has_checks(m) ? sx_px(a, 24) : sx_px(a, a->theme.padding);
}

/* "Label\tCtrl+N": the key after a tab is drawn on the right, dim */
static const char *key_of(const char *label)
{
    const char *tab = strchr(label, '\t');
    return tab ? tab + 1 : NULL;
}

static int label_len(const char *label)
{
    const char *tab = strchr(label, '\t');
    return tab ? (int) (tab - label) : (int) strlen(label);
}

static void measure(SxMenu *m, int *w, int *h)
{
    SxApp *a = m->app;
    int widest = 0, keys = 0;
    *h = 2;                     /* the 1 px border, top and bottom */
    for (int i = 0; i < m->n; i++) {
        if (m->items[i].kind == IT_SEP) {
            *h += sep_h(a);
            continue;
        }
        *h += item_h(a);
        const char *l = m->items[i].label, *k = key_of(l);
        int tw = sx_text_width_n(a, a->font, l, label_len(l));
        if (tw > widest)
            widest = tw;
        if (k && sx_text_width(a, a->font, k) > keys)
            keys = sx_text_width(a, a->font, k);
    }
    *w = 2 + gutter(m) + widest + sx_px(a, 48);    /* room for the ▸ of a submenu */
    if (keys)
        *w += keys;
}

static int item_y(SxMenu *m, int i)
{
    SxApp *a = m->app;
    int y = 1;
    for (int k = 0; k < i; k++)
        y += m->items[k].kind == IT_SEP ? sep_h(a) : item_h(a);
    return y;
}

static int item_at(SxMenu *m, int y)
{
    SxApp *a = m->app;
    int top = 1;
    for (int i = 0; i < m->n; i++) {
        int h = m->items[i].kind == IT_SEP ? sep_h(a) : item_h(a);
        if (y >= top && y < top + h)
            return m->items[i].kind == IT_SEP || m->items[i].off ? -1 : i;
        top += h;
    }
    return -1;
}

/* ---- drawing ---- */
static void paint(SxWindow *w, SxCanvas *c, void *data)
{
    SxMenu *m = data;
    if (!m)                     /* closed, going */
        return;
    SxApp *a = m->app;
    SxTheme *t = &a->theme;
    sx_fill(c, &t->border, 0, 0, w->w, w->h);
    sx_fill(c, &t->bg, 1, 1, w->w - 2, w->h - 2);
    int ih = item_h(a), g = gutter(m), pad = sx_px(a, t->padding);
    for (int i = 0; i < m->n; i++) {
        Item *it = &m->items[i];
        int y = item_y(m, i);
        if (it->kind == IT_SEP) {
            sx_fill(c, &t->border, pad, y + sep_h(a) / 2, w->w - 2 * pad, 1);
            continue;
        }
        int hot = i == m->hot || (m->child && it->sub == m->child);
        if (hot) {
            XftColor tint;
            sx_color_mix(a, &t->bg, &t->accent, 22, &tint);
            sx_fill(c, &tint, 1, y, w->w - 2, ih);
        }
        int ty = y + (ih - sx_font_height(a->font)) / 2;
        sx_text_n(c, a->font, it->off ? &t->disabled : &t->fg, 1 + g, ty, it->label, label_len(it->label));
        const char *key = key_of(it->label);
        if (key)
            sx_text(c, a->font, it->off ? &t->disabled : &t->dim,
                    w->w - 1 - sx_px(a, 16) - sx_text_width(a, a->font, key), ty, key);
        double cy = y + ih / 2.0, s = sx_px(a, 4), lw = sx_px(a, 1) > 0 ? 1.5 * sx_px(a, 1) : 1.5;
        if (it->kind == IT_CHECK && it->on) {
            double cx = 1 + g / 2.0;
            sx_line(c, &t->accent, cx - s, cy, cx - s / 3, cy + s * 0.7, lw);
            sx_line(c, &t->accent, cx - s / 3, cy + s * 0.7, cx + s, cy - s * 0.8, lw);
        }
        if (it->kind == IT_SUB) {          /* ▸ as two strokes */
            double cx = w->w - pad - s;
            sx_line(c, hot ? &t->fg : &t->dim, cx - s / 2, cy - s, cx + s / 2, cy, lw);
            sx_line(c, hot ? &t->fg : &t->dim, cx + s / 2, cy, cx - s / 2, cy + s, lw);
        }
    }
}

/* ---- opening and closing ---- */
static SxMenu *root_of(SxMenu *m)
{
    while (m->parent)
        m = m->parent;
    return m;
}

static void close_one(SxMenu *m)
{
    if (m->child)
        close_one(m->child);
    if (m->win) {
        /* the window goes only after this event, and the menu may be freed before that (its owner's
         * on_done): whatever still reaches the window (a mouse move queued behind the click, a
         * redraw) must not find the menu any more */
        m->win->on_destroy = NULL;
        m->win->on_outside = NULL;
        m->win->data = NULL;
        if (m->view)
            m->view->data = NULL;
        m->view = NULL;
        sx_window_close(m->win);
        m->win = NULL;
    }
    if (m->parent && m->parent->child == m)
        m->parent->child = NULL;
    m->hot = -1;
}

static void close_all(SxMenu *m)
{
    SxMenu *r = root_of(m);
    int was_open = r->win != NULL;
    close_one(r);
    if (was_open && r->on_done)
        r->on_done(r, r->done_data);
}

static const SxClass VIEW;

static void open_at(SxMenu *m, SxMenu *parent, int x, int y, Time t);

static void open_child(SxMenu *m, int i)
{
    Item *it = &m->items[i];
    if (it->kind != IT_SUB || m->child == it->sub)
        return;
    if (m->child)
        close_one(m->child);
    if (!it->sub->n)
        return;
    int w, h;
    measure(m, &w, &h);
    int cw, ch;
    measure(it->sub, &cw, &ch);
    int sw = DisplayWidth(m->app->dpy, m->app->screen);
    int x = m->x + m->win->w - 1;
    if (x + cw > sw)            /* no room on the right: open to the left */
        x = m->x - cw + 1;
    open_at(it->sub, m, x, m->y + item_y(m, i) - 1, CurrentTime);
}

static void choose(SxMenu *m, int i)
{
    Item *it = &m->items[i];
    if (it->kind == IT_SUB) {
        open_child(m, i);
        if (m->child) {
            m->child->hot = -1;
            for (int k = 0; k < m->child->n && m->child->hot < 0; k++)
                if (m->child->items[k].kind != IT_SEP && !m->child->items[k].off)
                    m->child->hot = k;
            sx_window_redraw(m->child->win);
        }
        return;
    }
    if (it->kind == IT_CHECK)
        it->on = !it->on;
    SxMenuAction act = it->act;
    void *data = it->data;
    close_all(m);
    if (act)
        act(m, i, data);
}

/* the menu's one widget covers its whole window */
static void view_motion(SxWidget *wd, int x, int y)
{
    (void) x;
    SxMenu *m = wd->data;
    if (!m)                     /* closed, going */
        return;
    int i = item_at(m, y);
    if (i == m->hot)
        return;
    m->hot = i;
    if (i >= 0 && m->items[i].kind == IT_SUB)
        open_child(m, i);
    else if (m->child && i >= 0)
        close_one(m->child);
    sx_window_redraw(m->win);
}

static void view_release(SxWidget *wd, int x, int y, int inside)
{
    (void) x;
    SxMenu *m = wd->data;
    /* the release of the click that opened the menu isn't a choice */
    if (!m || !inside || root_of(m)->opened == 0)
        return;
    int i = item_at(m, y);
    if (i >= 0)
        choose(m, i);
}

static void view_press(SxWidget *wd, int x, int y, int button)
{
    (void) x; (void) y; (void) button;
    if (wd->data)
        root_of(wd->data)->opened = 1;  /* from now on a release chooses */
}

/* keys arrive at the first menu (it has the keyboard); the deepest open one acts on them */
static int view_key(SxWidget *wd, KeySym ks, const char *text, unsigned state)
{
    (void) text; (void) state;
    SxMenu *m = wd->data;
    if (!m)
        return 1;
    while (m->child)
        m = m->child;
    int dir = 0;
    switch (ks) {
    case XK_Up: dir = -1; break;
    case XK_Down: dir = 1; break;
    case XK_Right:
        if (m->hot >= 0 && m->items[m->hot].kind == IT_SUB)
            choose(m, m->hot);
        return 1;
    case XK_Left:
        if (m->parent)
            close_one(m);
        else
            return 1;
        sx_window_redraw(m->parent ? m->parent->win : root_of(wd->data)->win);
        return 1;
    case XK_Escape:
        if (m->parent)
            close_one(m);
        else
            close_all(m);
        return 1;
    case XK_Return: case XK_KP_Enter: case XK_space:
        root_of(m)->opened = 1;
        if (m->hot >= 0)
            choose(m, m->hot);
        return 1;
    default:
        return 1;
    }
    for (int k = 1; k <= m->n; k++) {
        int i = ((m->hot < 0 ? (dir > 0 ? -1 : 0) : m->hot) + dir * k + 2 * m->n) % m->n;
        if (m->items[i].kind != IT_SEP && !m->items[i].off) {
            m->hot = i;
            break;
        }
    }
    sx_window_redraw(m->win);
    return 1;
}

static const SxClass VIEW = { .name = "menu", .motion = view_motion, .press = view_press,
                              .release = view_release, .key = view_key };

static void on_outside(SxWindow *w, void *data)
{
    (void) w;
    close_all(data);
}

static void on_gone(SxWindow *w, void *data)
{
    (void) w;
    SxMenu *m = data;
    m->win = NULL;
}

void sx_menu_size(SxMenu *m, int *w, int *h)
{
    measure(m, w, h);
}

static void open_at(SxMenu *m, SxMenu *parent, int x, int y, Time t)
{
    SxApp *a = m->app;
    int w, h;
    measure(m, &w, &h);
    int sw = DisplayWidth(a->dpy, a->screen), sh = DisplayHeight(a->dpy, a->screen);
    if (x + w > sw)
        x = sw - w;
    if (y + h > sh)
        y = sh - h;
    m->x = x < 0 ? 0 : x;
    m->y = y < 0 ? 0 : y;
    m->parent = parent;
    m->child = NULL;
    if (parent)
        parent->child = m;
    m->win = sx_popup_new(a, m->x, m->y, w, h, paint, NULL, m);
    if (!m->win)
        return;
    m->win->popup = parent ? SX_POPUP_SUBMENU : SX_POPUP_MENU;
    m->win->on_outside = on_outside;
    m->win->on_destroy = on_gone;
    m->opened = parent ? m->opened : (t ? 0 : 1);
    SxWidget *view = calloc(1, sizeof *view);
    view->cls = &VIEW;
    view->visible = view->focusable = 1;
    view->data = m;
    m->view = view;
    sx_window_add(m->win, view);
    sx_widget_place(view, 0, 0, w, h);
    sx_window_focus(m->win, view);
}

/* open it at x, y on the screen. clicked: it was opened by a mouse press (whose release then
 * doesn't choose anything); 0 when opened by a key. */
void sx_menu_popup(SxMenu *m, int x, int y, int clicked)
{
    m->hot = -1;
    open_at(m, NULL, x, y, clicked ? 1 : 0);
}

void sx_menu_popup_at_pointer(SxMenu *m, int clicked)
{
    Window r, ch;
    int x, y, wx, wy;
    unsigned mask;
    XQueryPointer(m->app->dpy, m->app->root, &r, &ch, &x, &y, &wx, &wy, &mask);
    sx_menu_popup(m, x, y, clicked);
}
