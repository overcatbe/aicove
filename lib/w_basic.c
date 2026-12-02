/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The simple ones: label, button, check box, radio button. */
#include "slynx.h"
#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* how tall a control is: one line of text plus room above and below */
int sx_control_height(SxApp *a)
{
    return sx_font_height(a->font) + 2 * sx_px(a, a->theme.spacing);
}

/* ---- label ------------------------------------------------------------------------------ */
typedef struct {
    SxWidget base;
    char *text;
    int style;
} Label;

static XftFont *label_font(Label *l)
{
    SxApp *a = l->base.win->app;
    return l->style == SX_LABEL_HEADING ? a->font_heading : l->style == SX_LABEL_SMALL ? a->font_small
         : l->style == SX_LABEL_BOLD ? a->font_bold : a->font;
}

static void label_paint(SxWidget *w, SxCanvas *c)
{
    Label *l = (Label *) w;
    SxTheme *t = &w->win->app->theme;
    const XftColor *col = w->disabled ? &t->disabled : l->style == SX_LABEL_NORMAL || l->style == SX_LABEL_HEADING ||
                                                           l->style == SX_LABEL_BOLD ? &t->fg : &t->dim;
    XftFont *f = label_font(l);
    char fit[1024];                     /* longer than its place: cut with "…", not over its neighbours */
    sx_text_fit(w->win->app, f, l->text, w->w > 0 ? w->w : 1 << 20, fit, sizeof fit);
    sx_text(c, f, col, w->x, w->y + (w->h - sx_font_height(f)) / 2, fit);
}

static void label_size(SxWidget *w, int *width, int *height)
{
    Label *l = (Label *) w;
    *width = sx_text_width(w->win->app, label_font(l), l->text);
    *height = sx_font_height(label_font(l));
}

static void label_destroy(SxWidget *w)
{
    free(((Label *) w)->text);
}

static const SxClass LABEL = { .name = "label", .paint = label_paint, .size = label_size, .destroy = label_destroy };

SxWidget *sx_label_new(SxWindow *win, const char *text, int style)
{
    Label *l = calloc(1, sizeof *l);
    l->base.cls = &LABEL;
    l->base.visible = 1;
    l->text = strdup(text);
    l->style = style;
    sx_window_add(win, &l->base);
    return &l->base;
}

void sx_label_set(SxWidget *w, const char *text)
{
    Label *l = (Label *) w;
    free(l->text);
    l->text = strdup(text);
    sx_widget_redraw(w);
}

/* ---- button ----------------------------------------------------------------------------- */
typedef struct {
    SxWidget base;
    char *text;
    int kind;
    char *icon, *tip;               /* sx_button_set_icon */
    SxImage *im;                    /* the icon at im_size, drawn for theme im_serial */
    int im_size;
    unsigned im_serial;
} Button;

static int icon_px(SxApp *a)
{
    return sx_font_height(a->font) + sx_px(a, 2);
}

/* the icon, loaded again when the size or the theme (its colours) changed; NULL: none */
static SxImage *button_icon(Button *b)
{
    SxApp *a = b->base.win->app;
    int size = icon_px(a);
    if (b->im && (b->im_size != size || b->im_serial != a->theme_serial)) {
        sx_image_free(b->im);
        b->im = NULL;
    }
    if (!b->im && b->icon && b->im_serial != a->theme_serial + 1u) {
        b->im = sx_icon_load_ours(a, b->icon, size);
        if (!b->im)
            b->im = sx_icon_load(a, b->icon, size);
        b->im_size = size;
        b->im_serial = b->im ? a->theme_serial : a->theme_serial + 1u;   /* none: don't look again */
    }
    return b->im;
}

static void button_paint(SxWidget *w, SxCanvas *c)
{
    Button *b = (Button *) w;
    SxApp *a = w->win->app;
    SxTheme *t = &a->theme;
    const XftColor *base = b->kind == SX_BUTTON_ACCENT ? &t->accent : b->kind == SX_BUTTON_DANGER ? &t->danger
                                                                                              : &t->surface;
    const XftColor *text = w->disabled ? &t->disabled : b->kind == SX_BUTTON_ACCENT ? &t->accent_text
                                                       : b->kind == SX_BUTTON_DANGER ? &t->fg : &t->fg;
    XftColor fill;
    sx_state_color(w, base, &fill);
    int r = sx_px(a, t->radius), bw = b->kind == SX_BUTTON_NORMAL ? sx_px(a, t->border_width) : 0;
    sx_rrect_border(c, &fill, &t->border, w->x, w->y, w->w, w->h, r, bw);
    sx_bevel(c, a, &fill, w->x + bw, w->y + bw, w->w - 2 * bw, w->h - 2 * bw, r > bw ? r - bw : 0,
             w->pressed);               /* 3D (theme "bevel"): raised; pressed: sunk */
    SxImage *im = button_icon(b);
    if (im) {
        int s = b->im_size;
        if (w->disabled)
            sx_image_draw_faded(c, im, w->x + (w->w - s) / 2, w->y + (w->h - s) / 2, s, s, 40);
        else
            sx_image_draw(c, im, w->x + (w->w - s) / 2, w->y + (w->h - s) / 2, s, s);
    } else {
        int tw = sx_text_width(a, a->font, b->text);
        sx_text(c, a->font, text, w->x + (w->w - tw) / 2, w->y + (w->h - sx_font_height(a->font)) / 2, b->text);
    }
    sx_focus_ring(w, c, w->x, w->y, w->w, w->h);
}

static void button_size(SxWidget *w, int *width, int *height)
{
    SxApp *a = w->win->app;
    Button *b = (Button *) w;
    *height = sx_control_height(a);
    if (button_icon(b))
        *width = *height + sx_px(a, 6);        /* a little wider than tall, like the icons */
    else
        *width = sx_text_width(a, a->font, b->text) + 2 * sx_px(a, a->theme.padding + 4);
}

static void button_motion(SxWidget *w, int x, int y)
{
    (void) x; (void) y;
    Button *b = (Button *) w;
    if (b->tip)
        sx_tip(w, w->x, w->y, w->w, w->h, b->tip);
}

static void button_press(SxWidget *w, int x, int y, int button)
{
    (void) x; (void) y; (void) button;
    sx_tip_forget(w);
}

static void button_release(SxWidget *w, int x, int y, int inside)
{
    (void) x; (void) y;
    if (inside)
        sx_widget_changed(w);
}

static int button_key(SxWidget *w, KeySym ks, const char *text, unsigned state)
{
    (void) text; (void) state;
    if (ks == XK_space || ks == XK_Return || ks == XK_KP_Enter) {
        sx_widget_changed(w);
        return 1;
    }
    return 0;
}

static void button_destroy(SxWidget *w)
{
    Button *b = (Button *) w;
    free(b->text);
    free(b->icon);
    free(b->tip);
    if (b->im)
        sx_image_free(b->im);
}

static const SxClass BUTTON = { .name = "button", .paint = button_paint, .size = button_size,
                                .press = button_press, .release = button_release, .motion = button_motion,
                                .key = button_key, .destroy = button_destroy };

SxWidget *sx_button_new(SxWindow *win, const char *text, int kind)
{
    Button *b = calloc(1, sizeof *b);
    b->base.cls = &BUTTON;
    b->base.visible = b->base.focusable = 1;
    b->text = strdup(text);
    b->kind = kind;
    sx_window_add(win, &b->base);
    return &b->base;
}

/* the words on it change (Delete → Really delete?); the window lays out again, it may be wider */
void sx_button_set_text(SxWidget *w, const char *text)
{
    Button *b = (Button *) w;
    free(b->text);
    b->text = strdup(text);
    sx_window_relayout(w->win);
    sx_widget_redraw(w);
}

void sx_button_set_icon(SxWidget *w, const char *icon, const char *tip)
{
    Button *b = (Button *) w;
    free(b->icon);
    free(b->tip);
    b->icon = icon ? strdup(icon) : NULL;
    b->tip = tip ? strdup(sx_tr(tip)) : NULL;
    if (b->im)
        sx_image_free(b->im);
    b->im = NULL;
    b->im_serial = 0;
    sx_widget_redraw(w);            /* no layout here: the window may not have all its widgets yet */
}

/* ---- check box, radio button and toggle switch: one widget, three looks ------------------- */
typedef struct {
    SxWidget base;
    char *text;
    int on;
    int radio, group;               /* radio: 1 a radio button, 2 a toggle switch (a pill and its knob),
                                     * 3 an accordion's header (▸ closed, ▾ open) */
} Check;

static int box_w(SxApp *a, const Check *k)
{
    return k->radio == 2 ? sx_px(a, 32) : k->radio == 3 ? sx_px(a, 10) : sx_px(a, 16);
}

static int box_size(SxApp *a)
{
    return sx_px(a, 16);
}

static void check_paint(SxWidget *w, SxCanvas *c)
{
    Check *k = (Check *) w;
    SxApp *a = w->win->app;
    SxTheme *t = &a->theme;
    int s = box_size(a), x = w->x, y = w->y + (w->h - s) / 2;
    XftColor fill;
    if (k->radio == 3) {                /* the accordion: a small triangle, right when closed, down when open */
        double z = sx_px(a, 10), ty = w->y + (w->h - z) / 2.0;
        const XftColor *col = w->hover ? &t->fg : &t->dim;
        if (k->on)
            sx_triangle(c, col, x, ty + z * 0.2, x + z, ty + z * 0.2, x + z / 2, ty + z * 0.85);
        else
            sx_triangle(c, col, x + z * 0.15, ty, x + z * 0.85, ty + z / 2, x + z * 0.15, ty + z);
        s = (int) z;
    } else if (k->radio == 2) {         /* the switch: a pill, the knob right when on */
        int pw = box_w(a, k), r = s / 2;
        double knob = s / 2.0 - sx_px(a, 3), kx = k->on ? x + pw - s / 2.0 : x + s / 2.0;
        if (k->on) {
            sx_state_color(w, &t->accent, &fill);
            sx_rrect(c, &fill, x, y, pw, s, r);
            sx_circle(c, &t->accent_text, kx, y + s / 2.0, knob);
        } else {
            sx_state_color(w, &t->surface, &fill);
            sx_rrect_border(c, &fill, &t->border, x, y, pw, s, r, sx_px(a, t->border_width));
            sx_circle(c, &t->dim, kx, y + s / 2.0, knob);
        }
        s = pw;                         /* the text after the whole pill */
    } else if (k->radio) {
        double cx = x + s / 2.0, cy = y + s / 2.0;
        if (k->on) {
            sx_state_color(w, &t->accent, &fill);
            sx_circle(c, &fill, cx, cy, s / 2.0);
            sx_circle(c, &t->accent_text, cx, cy, s * 0.18);
        } else {
            sx_state_color(w, &t->surface, &fill);
            sx_circle(c, &t->border, cx, cy, s / 2.0);
            sx_circle(c, &fill, cx, cy, s / 2.0 - sx_px(a, t->border_width));
        }
    } else {
        int r = sx_px(a, t->radius);
        if (k->on) {
            sx_state_color(w, &t->accent, &fill);
            sx_rrect(c, &fill, x, y, s, s, r);
            /* the tick: two strokes */
            double lw = s * 0.14;
            sx_line(c, &t->accent_text, x + s * 0.22, y + s * 0.52, x + s * 0.42, y + s * 0.72, lw);
            sx_line(c, &t->accent_text, x + s * 0.40, y + s * 0.72, x + s * 0.78, y + s * 0.30, lw);
        } else {
            sx_state_color(w, &t->surface, &fill);
            sx_rrect_border(c, &fill, &t->border, x, y, s, s, r, sx_px(a, t->border_width));
            int cb = sx_px(a, t->border_width);
            sx_bevel(c, a, &fill, x + cb, y + cb, s - 2 * cb, s - 2 * cb, r > cb ? r - cb : 0, 1);   /* sunk */
        }
    }
    /* one line, never wrapped: what doesn't fit the room it was given ends in "…" (a narrow column must not have it drawn over its neighbour) */
    int tx = x + s + sx_px(a, t->spacing);
    char fit[512];
    sx_text_fit(a, a->font, k->text, w->x + w->w - tx, fit, sizeof fit);
    sx_text(c, a->font, w->disabled ? &t->disabled : &t->fg, tx,
            w->y + (w->h - sx_font_height(a->font)) / 2, fit);
    sx_focus_ring(w, c, x, y, s, box_size(a));
}

static void check_size(SxWidget *w, int *width, int *height)
{
    SxApp *a = w->win->app;
    *width = box_w(a, (Check *) w) + sx_px(a, a->theme.spacing) + sx_text_width(a, a->font, ((Check *) w)->text);
    *height = sx_control_height(a);
}

static void check_toggle(SxWidget *w)
{
    Check *k = (Check *) w;
    if (k->radio == 1 && k->on)
        return;                 /* a radio is switched off by choosing another one */
    sx_check_set(w, !k->on);
    sx_widget_changed(w);
}

static void check_release(SxWidget *w, int x, int y, int inside)
{
    (void) x; (void) y;
    if (inside)
        check_toggle(w);
}

static int check_key(SxWidget *w, KeySym ks, const char *text, unsigned state)
{
    (void) text; (void) state;
    if (ks == XK_space || ks == XK_Return || ks == XK_KP_Enter) {
        check_toggle(w);
        return 1;
    }
    return 0;
}

static void check_destroy(SxWidget *w)
{
    free(((Check *) w)->text);
}

static const SxClass CHECK = { .name = "check", .paint = check_paint, .size = check_size,
                               .release = check_release, .key = check_key, .destroy = check_destroy };

static SxWidget *check_new(SxWindow *win, const char *text, int on, int radio, int group)
{
    Check *k = calloc(1, sizeof *k);
    k->base.cls = &CHECK;
    k->base.visible = k->base.focusable = 1;
    k->text = strdup(text);
    k->radio = radio;
    k->group = group;
    sx_window_add(win, &k->base);
    sx_check_set(&k->base, on);
    return &k->base;
}

SxWidget *sx_check_new(SxWindow *win, const char *text, int on)
{
    return check_new(win, text, on, 0, 0);
}

SxWidget *sx_radio_new(SxWindow *win, const char *text, int group, int on)
{
    return check_new(win, text, on, 1, group);
}

/* an accordion's header: ▸ text, a click opens (▾) and closes it; on_change, sx_check_get open */
SxWidget *sx_fold_header_new(SxWindow *win, const char *text, int open)
{
    return check_new(win, text, open, 3, 0);
}

/* on or off as a switch (sx_check_get / sx_check_set as a check box) */
SxWidget *sx_toggle_new(SxWindow *win, const char *text, int on)
{
    return check_new(win, text, on, 2, 0);
}

void sx_check_set_text(SxWidget *w, const char *text)
{
    Check *k = (Check *) w;
    free(k->text);
    k->text = strdup(text);
    sx_widget_redraw(w);
}

int sx_check_get(SxWidget *w)
{
    return ((Check *) w)->on;
}

void sx_check_set(SxWidget *w, int on)
{
    Check *k = (Check *) w;
    k->on = !!on;
    if (k->radio == 1 && k->on)          /* the others in the group go off */
        for (int i = 0; i < w->win->n_widgets; i++) {
            SxWidget *o = w->win->widgets[i];
            if (o != w && o->cls == &CHECK && ((Check *) o)->radio == 1 && ((Check *) o)->group == k->group)
                ((Check *) o)->on = 0;
        }
    sx_widget_redraw(w);
}

/* ---- paragraph: text over several lines, wrapped at the widget's width -------------------- */
typedef struct {
    SxWidget base;
    char *text;
    int style;
} Para;

static XftFont *para_font(Para *p)
{
    SxApp *a = p->base.win->app;
    return p->style == SX_LABEL_HEADING ? a->font_heading : p->style == SX_LABEL_SMALL ? a->font_small : a->font;
}

/* Walks the text line by line as it wraps at width: a line ends at a newline, or before the word
 * that would not fit (a word longer than the whole width gets a line of its own). For each line,
 * draw() is called if it's given; returns the number of lines. A line that starts with "•  " (a
 * bullet) goes on under its text, not under the dot. */
static int para_lines(Para *p, int width, SxCanvas *c, const XftColor *col)
{
    SxApp *a = p->base.win->app;
    XftFont *f = para_font(p);
    int lh = sx_font_height(f), n = 0, hang = 0, bullet_w = sx_text_width(a, f, "•  ");
    const char *s = p->text;
    while (*s) {
        if (s == p->text || s[-1] == '\n')    /* a new line of the text: a bullet hangs what follows */
            hang = !strncmp(s, "•  ", strlen("•  ")) ? bullet_w : 0;
        int indent = s == p->text || s[-1] == '\n' ? 0 : hang, room = width - indent;
        const char *end = s, *fit = NULL;
        while (*end && *end != '\n') {
            const char *word_end = end;
            while (*word_end == ' ')
                word_end++;
            while (*word_end && *word_end != ' ' && *word_end != '\n')
                word_end++;
            if (sx_text_width_n(a, f, s, (int) (word_end - s)) > room && fit)
                break;
            fit = end = word_end;
        }
        if (c)
            sx_text_n(c, f, col, p->base.x + indent, p->base.y + n * lh, s, (int) (end - s));
        n++;
        s = end;
        while (*s == ' ')
            s++;
        if (*s == '\n')
            s++;
    }
    return n;
}

static void para_paint(SxWidget *w, SxCanvas *c)
{
    Para *p = (Para *) w;
    SxTheme *t = &w->win->app->theme;
    const XftColor *col = w->disabled ? &t->disabled : p->style == SX_LABEL_NORMAL || p->style == SX_LABEL_HEADING
                                                           ? &t->fg : &t->dim;
    para_lines(p, w->w, c, col);
}

static void para_size(SxWidget *w, int *width, int *height)
{
    Para *p = (Para *) w;
    *width = sx_text_width(w->win->app, para_font(p), p->text);
    *height = sx_font_height(para_font(p));
}

int sx_para_height(SxWidget *w, int width)
{
    Para *p = (Para *) w;
    return para_lines(p, width, NULL, NULL) * sx_font_height(para_font(p));
}

static void para_destroy(SxWidget *w)
{
    free(((Para *) w)->text);
}

static const SxClass PARA = { .name = "paragraph", .paint = para_paint, .size = para_size, .destroy = para_destroy,
                              .height_for = sx_para_height };

SxWidget *sx_para_new(SxWindow *win, const char *text, int style)
{
    Para *p = calloc(1, sizeof *p);
    p->base.cls = &PARA;
    p->base.visible = 1;
    p->text = strdup(text);
    p->style = style;
    sx_window_add(win, &p->base);
    return &p->base;
}

void sx_para_set(SxWidget *w, const char *text)
{
    Para *p = (Para *) w;
    free(p->text);
    p->text = strdup(text);
    sx_widget_redraw(w);
}

/* ---- sample: a text in a font of its own (a font chooser's preview) ------------------------ */
typedef struct {
    SxWidget base;
    char *text;
    XftFont *font;          /* NULL: the normal font */
} Sample;

static XftFont *sample_font(Sample *s)
{
    return s->font ? s->font : s->base.win->app->font;
}

static void sample_paint(SxWidget *w, SxCanvas *c)
{
    Sample *s = (Sample *) w;
    SxTheme *t = &w->win->app->theme;
    sx_canvas_clip(c, w->x, w->y, w->w, w->h);
    sx_text(c, sample_font(s), w->disabled ? &t->disabled : &t->fg, w->x, w->y, s->text);
    sx_canvas_unclip(c);
}

static void sample_size(SxWidget *w, int *width, int *height)
{
    Sample *s = (Sample *) w;
    XftFont *f = sample_font(s);
    *width = sx_text_width(w->win->app, f, s->text);
    *height = f->ascent + f->descent;
}

static void sample_destroy(SxWidget *w)
{
    Sample *s = (Sample *) w;
    if (s->font)
        XftFontClose(w->win->app->dpy, s->font);
    free(s->text);
}

static const SxClass SAMPLE = { .name = "sample", .paint = sample_paint, .size = sample_size,
                                .destroy = sample_destroy };

SxWidget *sx_sample_new(SxWindow *win, const char *text)
{
    Sample *s = calloc(1, sizeof *s);
    s->base.cls = &SAMPLE;
    s->base.visible = 1;
    s->text = strdup(text);
    sx_window_add(win, &s->base);
    return &s->base;
}

/* spec: a fontconfig name; "size=" grows with the scale like the theme's fonts */
void sx_sample_set_font(SxWidget *w, const char *spec)
{
    Sample *s = (Sample *) w;
    SxApp *a = w->win->app;
    if (s->font)
        XftFontClose(a->dpy, s->font);
    s->font = sx_font_open(a, spec);
    sx_window_relayout(w->win);         /* a bigger font needs a taller line */
    sx_widget_redraw(w);
}

/* ---- swatch: a small box in one colour (a colour field's preview) -------------------------- */
typedef struct {
    SxWidget base;
    XftColor color;
    int has;
} Swatch;

static void swatch_paint(SxWidget *w, SxCanvas *c)
{
    Swatch *s = (Swatch *) w;
    SxTheme *t = &w->win->app->theme;
    int side = w->h < w->w ? w->h : w->w;
    sx_rrect_border(c, s->has ? &s->color : &t->bg, &t->border, w->x, w->y + (w->h - side) / 2, side, side,
                    sx_px(w->win->app, t->radius), 1);
}

static void swatch_size(SxWidget *w, int *width, int *height)
{
    *width = *height = sx_control_height(w->win->app);
}

static void swatch_press(SxWidget *w, int x, int y, int button)
{
    (void) x; (void) y;
    if (button == Button1)
        sx_widget_changed(w);       /* clicked: whoever cares opens a chooser, picks it … */
}

static const SxClass SWATCH = { .name = "swatch", .paint = swatch_paint, .size = swatch_size, .press = swatch_press };

SxWidget *sx_swatch_new(SxWindow *win)
{
    Swatch *s = calloc(1, sizeof *s);
    s->base.cls = &SWATCH;
    s->base.visible = 1;
    sx_window_add(win, &s->base);
    return &s->base;
}

/* anything X knows as a colour ("#d4ff02", "steelblue"); 0 = not a colour (the box shows empty) */
int sx_swatch_set(SxWidget *w, const char *color)
{
    Swatch *s = (Swatch *) w;
    SxApp *a = w->win->app;
    s->has = color && *color && XftColorAllocName(a->dpy, a->visual, a->cmap, color, &s->color);
    sx_widget_redraw(w);
    return s->has;
}

/* ---- rule: a thin line between rows ---------------------------------------------------------- */
void sx_rule_color(SxApp *app, XftColor *out)
{
    sx_color_mix(app, &app->theme.bg, &app->theme.border, 70, out);
}

static void rule_paint(SxWidget *w, SxCanvas *c)
{
    XftColor col;
    sx_rule_color(w->win->app, &col);
    sx_fill(c, &col, w->x, w->y + (w->h - 1) / 2, w->w, 1);
}

static void rule_size(SxWidget *w, int *width, int *height)
{
    (void) w;
    *width = 1;
    *height = 1;
}

static const SxClass RULE = { .name = "rule", .paint = rule_paint, .size = rule_size };

SxWidget *sx_rule_new(SxWindow *win)
{
    SxWidget *w = calloc(1, sizeof *w);
    w->cls = &RULE;
    w->visible = 1;
    sx_window_add(win, w);
    return w;
}
