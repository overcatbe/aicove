/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A text field of several lines (an editor for a little text: options, a list, a note).
 *
 * The text is one buffer with "\n" between the lines; the cursor is a byte offset, always at the
 * start of a character (UTF-8). It's shown in rows: without wrapping a row is a line, and a long one
 * runs on to the right (the view follows the cursor sideways); with sx_textbox_wrap a long line
 * goes on in the next row, broken after a space (a word longer than the row: between characters).
 * Up and Down go by rows and keep the column the cursor was in (in pixels, as a proportional font
 * has no columns). It tells (on_change) after every edit.
 * The clipboard: Ctrl+V pastes at the cursor; Ctrl+A selects everything (shown), then typing,
 * Backspace, Delete or Ctrl+V replace it, Ctrl+C copies it, Ctrl+X cuts it. */
#include "slynx.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    SxWidget base;
    char *text;
    int len, cap;
    int cursor;             /* byte offset */
    int top;                /* the first line shown */
    int left;               /* pixels the lines are moved left, for a long line */
    int want_x;             /* Up/Down: the x the cursor came from (-1: take it from the cursor) */
    int rows;               /* how many lines high it likes to be */
    int chars;              /* how wide, in characters (0: the usual) */
    int wrap;               /* long lines go on in the next row */
    int all;                /* everything selected (Ctrl+A) */
    /* the rows: where each starts and ends (bytes); made again after an edit or a new width */
    int *rs, *re, n_rows, rows_cap, rows_w, rows_dirty;
} Text;

static int pad(SxApp *a)
{
    return sx_px(a, a->theme.spacing);
}

static int line_h(SxApp *a)
{
    return sx_font_height(a->font) + sx_px(a, 2);
}

static int visible_rows(Text *t)
{
    SxApp *a = t->base.win->app;
    int n = (t->base.h - 2 * pad(a)) / line_h(a);
    return n > 1 ? n : 1;
}

static int line_start(Text *t, int i)
{
    while (i > 0 && t->text[i - 1] != '\n')
        i--;
    return i;
}

static int line_end(Text *t, int i)
{
    while (i < t->len && t->text[i] != '\n')
        i++;
    return i;
}

static int prev_char(Text *t, int i)
{
    if (i <= 0)
        return 0;
    i--;
    while (i > 0 && ((unsigned char) t->text[i] & 0xC0) == 0x80)
        i--;
    return i;
}

static int next_char(Text *t, int i)
{
    if (i >= t->len)
        return t->len;
    i++;
    while (i < t->len && ((unsigned char) t->text[i] & 0xC0) == 0x80)
        i++;
    return i;
}

/* the room a row has, in pixels */
static int room(Text *t)
{
    SxApp *a = t->base.win->app;
    return t->base.w - 2 * pad(a) - sx_px(a, 8);
}

static void add_row(Text *t, int s, int e)
{
    if (t->n_rows == t->rows_cap) {
        int cap = t->rows_cap ? t->rows_cap * 2 : 32;
        int *rs = realloc(t->rs, sizeof *rs * (size_t) cap), *re;
        if (!rs)
            return;
        t->rs = rs;
        if (!(re = realloc(t->re, sizeof *re * (size_t) cap)))
            return;
        t->re = re;
        t->rows_cap = cap;
    }
    t->rs[t->n_rows] = s;
    t->re[t->n_rows++] = e;
}

/* the rows, made again when the text or the width changed */
static void make_rows(Text *t)
{
    int w = room(t);
    if (!t->rows_dirty && t->rows_w == w && t->n_rows)
        return;
    SxApp *a = t->base.win->app;
    t->n_rows = 0;
    t->rows_w = w;
    t->rows_dirty = 0;
    for (int i = 0;;) {
        int e = line_end(t, i);
        if (!t->wrap || w <= 0) {
            add_row(t, i, e);
        } else {
            for (int s = i;;) {     /* as much as fits; broken after the last space in it */
                int x = 0, k = s, space = -1;
                while (k < e) {
                    int nk = next_char(t, k), cw = sx_text_width_n(a, a->font, t->text + k, nk - k);
                    if (x + cw > w && k > s)
                        break;
                    x += cw;
                    if (t->text[k] == ' ')
                        space = nk;
                    k = nk;
                }
                if (k >= e) {
                    add_row(t, s, e);
                    break;
                }
                int brk = space > s ? space : k;
                add_row(t, s, brk);
                s = brk;
            }
        }
        if (e >= t->len)
            break;
        i = e + 1;
    }
}

static int n_rows(Text *t)
{
    make_rows(t);
    return t->n_rows > 0 ? t->n_rows : 1;
}

/* the row the byte offset i is in (at a break between rows: the next one) */
static int row_of(Text *t, int i)
{
    make_rows(t);
    int r = 0;
    for (int k = 0; k < t->n_rows && t->rs[k] <= i; k++)
        r = k;
    return r;
}

/* how far into row r the cursor can go: its end, or before it when the row goes on in the next */
static int row_last(Text *t, int r)
{
    if (r + 1 < t->n_rows && t->rs[r + 1] == t->re[r])
        return prev_char(t, t->re[r]);
    return t->re[r];
}

/* in row r: the character nearest to x pixels */
static int at_x(Text *t, int r, int x)
{
    SxApp *a = t->base.win->app;
    make_rows(t);
    if (r < 0)
        r = 0;
    if (r >= t->n_rows)
        r = t->n_rows - 1;
    int s = t->rs[r], e = row_last(t, r), best = s, best_d = 1 << 30;
    for (int i = s;; i = next_char(t, i)) {
        int d = abs(sx_text_width_n(a, a->font, t->text + s, i - s) - x);
        if (d < best_d)
            best_d = d, best = i;
        if (i >= e)
            break;
    }
    return best;
}

static int cursor_x(Text *t)
{
    SxApp *a = t->base.win->app;
    int s = t->rs[row_of(t, t->cursor)];
    return sx_text_width_n(a, a->font, t->text + s, t->cursor - s);
}

/* the cursor stays in view: up, down and (without wrapping) sideways */
static void follow(Text *t)
{
    SxApp *a = t->base.win->app;
    int l = row_of(t, t->cursor), rows = visible_rows(t);
    if (l < t->top)
        t->top = l;
    if (l >= t->top + rows)
        t->top = l - rows + 1;
    if (t->wrap) {
        t->left = 0;
        return;
    }
    int room_ = room(t), cx = cursor_x(t);
    if (cx - t->left > room_)
        t->left = cx - room_ + sx_px(a, 40);
    if (cx - t->left < 0)
        t->left = cx > sx_px(a, 40) ? cx - sx_px(a, 40) : 0;
}

static void paint(SxWidget *w, SxCanvas *c)
{
    Text *t = (Text *) w;
    SxApp *a = w->win->app;
    SxTheme *th = &a->theme;
    int r = sx_px(a, th->radius), bw = sx_px(a, th->border_width) > 0 ? sx_px(a, th->border_width) : 1;
    sx_rrect_border(c, &th->surface, w->focus ? &th->focus : &th->border, w->x, w->y, w->w, w->h, r, bw);
    int p = pad(a), lh = line_h(a), rows = visible_rows(t), n = n_rows(t);
    if (t->top > n - rows)          /* room for more (it grew): no rows left hidden above */
        t->top = n - rows > 0 ? n - rows : 0;
    sx_canvas_clip(c, w->x + p, w->y + p, w->w - 2 * p, w->h - 2 * p);
    const XftColor *ink = w->disabled ? &th->disabled : &th->fg;
    int cur = row_of(t, t->cursor);
    for (int row = 0; row < rows && t->top + row < t->n_rows; row++) {
        int r = t->top + row, s = t->rs[r], e = t->re[r];
        int y = w->y + p + row * lh;
        if (t->all && e > s) {      /* selected: the text on the accent */
            XftColor sel;
            sx_color_mix(a, &th->surface, &th->accent, 40, &sel);
            sx_fill(c, &sel, w->x + p - t->left, y, sx_text_width_n(a, a->font, t->text + s, e - s), lh);
            XftColorFree(a->dpy, a->visual, a->cmap, &sel);
        }
        sx_text_n(c, a->font, ink, w->x + p - t->left, y, t->text + s, e - s);
        if (w->focus && r == cur)
            sx_fill(c, &th->focus, w->x + p - t->left + cursor_x(t), y, sx_px(a, 2) > 0 ? sx_px(a, 2) : 1,
                    sx_font_height(a->font));
    }
    sx_canvas_unclip(c);
    if (n > rows) {                     /* more lines than fit: a thin bar on the right */
        int track = w->h - 2 * p, bh = track * rows / n, by = track * t->top / n;
        if (bh < sx_px(a, 12))
            bh = sx_px(a, 12);
        if (by + bh > track)
            by = track - bh;
        sx_fill(c, &th->dim, w->x + w->w - sx_px(a, 4) - bw, w->y + p + by, sx_px(a, 3), bh);
    }
}

static void size(SxWidget *w, int *width, int *height)
{
    Text *t = (Text *) w;
    SxApp *a = w->win->app;
    *width = t->chars ? t->chars * sx_text_width(a, a->font, "0") + 2 * pad(a) : sx_px(a, 480);
    *height = t->rows * line_h(a) + 2 * pad(a);
}

static void middle_pasted(const char *text, void *data);

static void press(SxWidget *w, int x, int y, int button)
{
    if (button != Button1 && button != Button2)
        return;
    Text *t = (Text *) w;
    SxApp *a = w->win->app;
    int row = (y - pad(a)) / line_h(a);
    if (row < 0)
        row = 0;
    t->cursor = at_x(t, t->top + row, x - pad(a) + t->left);
    t->want_x = -1;
    if (button == Button2)              /* middle click: the selection (PRIMARY) goes in here */
        sx_primary_get(a, middle_pasted, t);
    sx_widget_redraw(w);
}

static int scroll(SxWidget *w, int x, int y, int dir)
{
    (void) x; (void) y;
    Text *t = (Text *) w;
    int max = n_rows(t) - visible_rows(t);
    int to = t->top + 3 * dir;
    if (to > max)
        to = max;
    if (to < 0)
        to = 0;
    if (to == t->top)
        return 0;
    t->top = to;
    sx_widget_redraw(w);
    return 1;
}

static void grow(Text *t, int more)
{
    if (t->len + more + 1 <= t->cap)
        return;
    while (t->len + more + 1 > t->cap)
        t->cap = t->cap ? t->cap * 2 : 256;
    t->text = realloc(t->text, (size_t) t->cap);
}

static void insert(Text *t, const char *s, int n)
{
    grow(t, n);
    memmove(t->text + t->cursor + n, t->text + t->cursor, (size_t) (t->len - t->cursor + 1));
    memcpy(t->text + t->cursor, s, (size_t) n);
    t->len += n;
    t->cursor += n;
    t->rows_dirty = 1;
}

static void erase(Text *t, int from, int to)
{
    memmove(t->text + from, t->text + to, (size_t) (t->len - to + 1));
    t->len -= to - from;
    t->cursor = from;
    t->rows_dirty = 1;
}

/* Up/Down by `n` rows, keeping the column (pixels) */
static void vertical(Text *t, int n)
{
    if (t->want_x < 0)
        t->want_x = cursor_x(t);
    int l = row_of(t, t->cursor) + n, last = n_rows(t) - 1;
    if (l < 0)
        l = 0;
    if (l > last)
        l = last;
    t->cursor = at_x(t, l, t->want_x);
}

static void clip_pasted(const char *text, void *data);

/* the whole text away (it was selected: what comes next replaces it) */
static void clear_all(Text *t)
{
    t->len = 0;
    t->text[0] = 0;
    t->cursor = 0;
    t->top = t->left = 0;
    t->all = 0;
    t->rows_dirty = 1;
}

static int key(SxWidget *w, KeySym ks, const char *text, unsigned state)
{
    Text *t = (Text *) w;
    int ctrl = state & ControlMask, edited = 0, keep_x = 0;
    if (ctrl && (ks == XK_a || ks == XK_A)) {
        t->all = t->len > 0;
        sx_widget_redraw(w);
        return 1;
    }
    if (ctrl && (ks == XK_c || ks == XK_C || ks == XK_Insert)) {
        if (t->all)
            sx_clip_set(w->win->app, t->text, 0);
        return 1;
    }
    if (ctrl && (ks == XK_x || ks == XK_X)) {
        if (t->all) {
            sx_clip_set(w->win->app, t->text, 0);
            clear_all(t);
            sx_widget_redraw(w);
            sx_widget_changed(w);
        }
        return 1;
    }
    if (ctrl && (ks == XK_v || ks == XK_V)) {
        sx_clip_get(w->win->app, clip_pasted, t);
        return 1;
    }
    if (t->all) {                   /* selected: an edit replaces it, a move just ends the selection */
        int replaces = ks == XK_BackSpace || ks == XK_Delete || ks == XK_KP_Delete || ks == XK_Return ||
                       ks == XK_KP_Enter || (text && (unsigned char) text[0] >= 0x20 && text[0] != 0x7f && !ctrl &&
                                             !(state & Mod1Mask));
        if (replaces) {
            clear_all(t);
            if (ks == XK_BackSpace || ks == XK_Delete || ks == XK_KP_Delete) {
                sx_widget_redraw(w);
                sx_widget_changed(w);
                return 1;
            }
        } else if (ks != XK_Shift_L && ks != XK_Shift_R && ks != XK_Control_L && ks != XK_Control_R) {
            t->all = 0;
            sx_widget_redraw(w);
        }
    }
    switch (ks) {
    case XK_Left: case XK_KP_Left: t->cursor = prev_char(t, t->cursor); break;
    case XK_Right: case XK_KP_Right: t->cursor = next_char(t, t->cursor); break;
    case XK_Up: case XK_KP_Up: vertical(t, -1); keep_x = 1; break;
    case XK_Down: case XK_KP_Down: vertical(t, 1); keep_x = 1; break;
    case XK_Page_Up: case XK_KP_Page_Up: vertical(t, -visible_rows(t)); keep_x = 1; break;
    case XK_Page_Down: case XK_KP_Page_Down: vertical(t, visible_rows(t)); keep_x = 1; break;
    case XK_Home: case XK_KP_Home: t->cursor = ctrl ? 0 : line_start(t, t->cursor); break;
    case XK_End: case XK_KP_End: t->cursor = ctrl ? t->len : line_end(t, t->cursor); break;
    case XK_BackSpace:
        if (t->cursor > 0)
            erase(t, prev_char(t, t->cursor), t->cursor), edited = 1;
        break;
    case XK_Delete: case XK_KP_Delete:
        if (t->cursor < t->len)
            erase(t, t->cursor, next_char(t, t->cursor)), edited = 1;
        break;
    case XK_Return: case XK_KP_Enter:
        insert(t, "\n", 1), edited = 1;
        break;
    case XK_Tab: case XK_ISO_Left_Tab:
        return 0;                       /* Tab goes on to the next field, as everywhere */
    default: {
        int n = (int) strlen(text);
        if (!n || (unsigned char) text[0] < 0x20 || text[0] == 0x7f || (state & (ControlMask | Mod1Mask)))
            return 0;
        insert(t, text, n), edited = 1;
    }
    }
    if (!keep_x)
        t->want_x = -1;
    follow(t);
    sx_widget_redraw(w);
    if (edited)
        sx_widget_changed(w);
    return 1;
}

/* the selection another program (or field) offers, in at the cursor; \r left out */
static void middle_pasted(const char *text, void *data)
{
    Text *t = data;
    if (!text || !*text)
        return;
    if (t->all)
        clear_all(t);
    char *c = strdup(text), *o = c;
    if (!c)
        return;
    for (const char *p = text; *p; p++)
        if (*p != '\r')
            *o++ = *p;
    *o = 0;
    insert(t, c, (int) strlen(c));
    free(c);
    follow(t);
    sx_widget_redraw(&t->base);
    sx_widget_changed(&t->base);
}

static void clip_pasted(const char *text, void *data)
{
    middle_pasted(text, data);
}

static void destroy(SxWidget *w)
{
    sx_primary_release(w);              /* a middle-click paste on its way here goes nowhere */
    free(((Text *) w)->text);
    free(((Text *) w)->rs);
    free(((Text *) w)->re);
}

static const SxClass TEXT = { .name = "text", .paint = paint, .size = size, .press = press, .key = key,
                              .destroy = destroy, .scroll = scroll, .swipe = 1 };

SxWidget *sx_textbox_new(SxWindow *win, const char *text, int rows)
{
    Text *t = calloc(1, sizeof *t);
    t->base.cls = &TEXT;
    t->base.visible = t->base.focusable = 1;
    t->rows = rows > 0 ? rows : 6;
    t->want_x = -1;
    sx_window_add(win, &t->base);
    sx_textbox_set(&t->base, text);
    return &t->base;
}

const char *sx_textbox_get(SxWidget *w)
{
    Text *t = (Text *) w;
    return t->text ? t->text : "";
}

void sx_textbox_set(SxWidget *w, const char *text)
{
    Text *t = (Text *) w;
    int n = text ? (int) strlen(text) : 0;
    t->len = 0;
    grow(t, n);
    memcpy(t->text, text ? text : "", (size_t) n);
    t->text[n] = 0;
    t->len = n;
    t->cursor = 0;
    t->top = t->left = 0;
    t->want_x = -1;
    t->rows_dirty = 1;
    t->all = 0;
    sx_widget_redraw(w);
}

/* the cursor after the last character, scrolled there (text put back to go on typing) */
void sx_textbox_cursor_end(SxWidget *w)
{
    Text *t = (Text *) w;
    t->cursor = t->len;
    t->want_x = -1;
    follow(t);
    sx_widget_redraw(w);
}

void sx_textbox_chars(SxWidget *w, int chars)
{
    ((Text *) w)->chars = chars;
}

void sx_textbox_wrap(SxWidget *w, int on)
{
    Text *t = (Text *) w;
    t->wrap = !!on;
    t->left = 0;
    t->rows_dirty = 1;
    sx_widget_redraw(w);
}

int sx_textbox_rows_for(SxWidget *w, int width)
{
    Text *t = (Text *) w;
    int was = t->base.w;
    t->base.w = width;              /* measured at that width, then as it was */
    t->rows_dirty = 1;
    int n = n_rows(t);
    t->base.w = was;
    t->rows_dirty = 1;
    return n;
}

int sx_textbox_row_height(SxWidget *w)
{
    return line_h(w->win->app);
}
