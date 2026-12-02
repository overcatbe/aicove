/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The colour chooser: a small window under a colour box.
 *
 *   ┌────────────────────────┬──┐
 *   │ saturation → brightness│hu│   the square: left white, right the full colour, down to black
 *   │ ↓                      │e │   the strip: every hue, top to bottom
 *   └────────────────────────┴──┘
 *   [ #rrggbb ]  [now]                type it, or see what it is
 *   ■ ■ ■ ■ ■ ■ ■ ■ ■                 the theme's own colours
 *   ■ ■ ■ ■ ■ ■ ■ ■ ■                 and some to start from
 *
 * Every change is told at once (live); a click outside or Escape closes it. Drawn with XRender:
 * the square is the hue, a white gradient from the left over it and a black one from the bottom;
 * the strip is one gradient through red, yellow, green, cyan, blue, magenta and back to red. */
#include "slynx.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N_THEME 9
static const char *const THEME_ROLES[N_THEME] = {
    "desktop", "background", "surface", "background-dark", "border", "foreground", "dim", "accent", "danger",
};
#define N_PRESETS 9
static const char *const PRESETS[N_PRESETS] = {
    "#000000", "#ffffff", "#5c9cf5", "#d4ff02", "#57ab5a", "#f0883e", "#a371f7", "#2bb3a6", "#ec6cb9",
};

typedef struct {
    SxWindow *win;
    double h, s, v;                 /* hue 0 … 360, saturation and value 0 … 1 */
    char hex[8];
    SxWidget *sv, *hue, *field, *now;
    SxWidget *boxes[N_THEME + N_PRESETS];
    char box_color[N_THEME + N_PRESETS][8];
    void (*picked)(const char *hex, void *data);
    void *data;
} Picker;

/* ---- colour maths ---- */
static void hsv_rgb(double h, double s, double v, double *r, double *g, double *b)
{
    double c = v * s, hh = fmod(h / 60.0, 6.0), x = c * (1 - fabs(fmod(hh, 2.0) - 1)), m = v - c;
    double rr = 0, gg = 0, bb = 0;
    if (hh < 1) rr = c, gg = x;
    else if (hh < 2) rr = x, gg = c;
    else if (hh < 3) gg = c, bb = x;
    else if (hh < 4) gg = x, bb = c;
    else if (hh < 5) rr = x, bb = c;
    else rr = c, bb = x;
    *r = rr + m, *g = gg + m, *b = bb + m;
}

static void rgb_hsv(double r, double g, double b, double *h, double *s, double *v)
{
    double mx = fmax(r, fmax(g, b)), mn = fmin(r, fmin(g, b)), d = mx - mn;
    *v = mx;
    *s = mx > 0 ? d / mx : 0;
    if (d <= 0)
        return;                     /* grey: the hue stays where it was */
    if (mx == r) *h = 60 * fmod((g - b) / d, 6.0);
    else if (mx == g) *h = 60 * ((b - r) / d + 2);
    else *h = 60 * ((r - g) / d + 4);
    if (*h < 0)
        *h += 360;
}

static XRenderColor render_rgb(double r, double g, double b, double a)
{
    /* premultiplied, as Render wants it */
    return (XRenderColor) { (unsigned short) (r * a * 0xffff), (unsigned short) (g * a * 0xffff),
                            (unsigned short) (b * a * 0xffff), (unsigned short) (a * 0xffff) };
}

static int parse_hex(const char *s, double *r, double *g, double *b)
{
    unsigned v;
    if (!s || strlen(s) != 7 || s[0] != '#' || sscanf(s + 1, "%6x", &v) != 1)
        return 0;
    *r = (v >> 16 & 0xff) / 255.0, *g = (v >> 8 & 0xff) / 255.0, *b = (v & 0xff) / 255.0;
    return 1;
}

/* ---- telling: the field, the boxes, whoever asked ---- */
static void changed(Picker *p, int from_field)
{
    double r, g, b;
    hsv_rgb(p->h, p->s, p->v, &r, &g, &b);
    snprintf(p->hex, sizeof p->hex, "#%02x%02x%02x", (int) lround(r * 255), (int) lround(g * 255),
             (int) lround(b * 255));
    if (!from_field)
        sx_entry_set(p->field, p->hex);
    sx_swatch_set(p->now, p->hex);
    sx_widget_redraw(p->sv);
    sx_widget_redraw(p->hue);
    if (p->picked)
        p->picked(p->hex, p->data);
}

static void set_hex(Picker *p, const char *hex, int from_field)
{
    double r, g, b;
    if (!parse_hex(hex, &r, &g, &b))
        return;
    rgb_hsv(r, g, b, &p->h, &p->s, &p->v);
    changed(p, from_field);
}

/* ---- the square ---- */
typedef struct {
    SxWidget base;
    Picker *p;
} Part;

static void sv_paint(SxWidget *w, SxCanvas *c)
{
    Picker *p = ((Part *) w)->p;
    Display *d = c->app->dpy;
    double r, g, b;
    hsv_rgb(p->h, 1, 1, &r, &g, &b);
    XRenderColor full = render_rgb(r, g, b, 1);
    XRenderFillRectangle(d, PictOpSrc, c->pic, &full, w->x, w->y, (unsigned) w->w, (unsigned) w->h);
    XFixed stops[2] = { XDoubleToFixed(0), XDoubleToFixed(1) };
    /* white from the left (saturation), then black from the bottom (value) */
    XLinearGradient across = { { 0, 0 }, { XDoubleToFixed(w->w), 0 } };
    XRenderColor white[2] = { render_rgb(1, 1, 1, 1), render_rgb(1, 1, 1, 0) };
    Picture gw = XRenderCreateLinearGradient(d, &across, stops, white, 2);
    XRenderComposite(d, PictOpOver, gw, None, c->pic, 0, 0, 0, 0, w->x, w->y, (unsigned) w->w, (unsigned) w->h);
    XRenderFreePicture(d, gw);
    XLinearGradient down = { { 0, 0 }, { 0, XDoubleToFixed(w->h) } };
    XRenderColor black[2] = { render_rgb(0, 0, 0, 0), render_rgb(0, 0, 0, 1) };
    Picture gb = XRenderCreateLinearGradient(d, &down, stops, black, 2);
    XRenderComposite(d, PictOpOver, gb, None, c->pic, 0, 0, 0, 0, w->x, w->y, (unsigned) w->w, (unsigned) w->h);
    XRenderFreePicture(d, gb);
    /* where the colour is: a ring that shows on light and dark */
    SxTheme *t = &c->app->theme;
    double mx = w->x + p->s * (w->w - 1), my = w->y + (1 - p->v) * (w->h - 1), rr = sx_px(c->app, 6);
    sx_circle(c, p->v > 0.6 && p->s < 0.4 ? &t->bg : &t->fg, mx, my, rr);   /* dark ring on light */
    XftColor now;
    hsv_rgb(p->h, p->s, p->v, &r, &g, &b);
    XRenderColor nc = render_rgb(r, g, b, 1);
    XftColorAllocValue(c->app->dpy, c->app->visual, c->app->cmap, &nc, &now);
    sx_circle(c, &now, mx, my, rr - sx_px(c->app, 2));
}

static void sv_at(SxWidget *w, int x, int y)
{
    Picker *p = ((Part *) w)->p;
    p->s = fmin(1, fmax(0, (double) x / (w->w - 1)));
    p->v = fmin(1, fmax(0, 1 - (double) y / (w->h - 1)));
    changed(p, 0);
}

static void sv_press(SxWidget *w, int x, int y, int button)
{
    if (button == Button1)
        sv_at(w, x, y);
}

static const SxClass SV = { .name = "colour square", .paint = sv_paint, .press = sv_press, .drag = sv_at };

/* ---- the hue strip ---- */
static void hue_paint(SxWidget *w, SxCanvas *c)
{
    Picker *p = ((Part *) w)->p;
    Display *d = c->app->dpy;
    XFixed stops[7];
    XRenderColor cols[7];
    for (int i = 0; i < 7; i++) {
        double r, g, b;
        hsv_rgb(i * 60.0, 1, 1, &r, &g, &b);
        stops[i] = XDoubleToFixed(i / 6.0);
        cols[i] = render_rgb(r, g, b, 1);
    }
    XLinearGradient down = { { 0, 0 }, { 0, XDoubleToFixed(w->h) } };
    Picture gh = XRenderCreateLinearGradient(d, &down, stops, cols, 7);
    XRenderComposite(d, PictOpSrc, gh, None, c->pic, 0, 0, 0, 0, w->x, w->y, (unsigned) w->w, (unsigned) w->h);
    XRenderFreePicture(d, gh);
    /* where the hue is: a bar across, dark edged */
    SxTheme *t = &c->app->theme;
    int my = w->y + (int) (p->h / 360.0 * (w->h - 1)), bh = sx_px(c->app, 2) > 1 ? sx_px(c->app, 2) : 2;
    sx_fill(c, &t->bg, w->x, my - bh, w->w, 3 * bh);
    sx_fill(c, &t->fg, w->x, my - bh / 2, w->w, bh);
}

static void hue_at(SxWidget *w, int x, int y)
{
    (void) x;
    Picker *p = ((Part *) w)->p;
    p->h = fmin(359.9, fmax(0, (double) y / (w->h - 1) * 360));
    if (p->s == 0)                  /* grey shows no hue: give it some colour to show it */
        p->s = 1;
    if (p->v == 0)
        p->v = 1;
    changed(p, 0);
}

static void hue_press(SxWidget *w, int x, int y, int button)
{
    if (button == Button1)
        hue_at(w, x, y);
}

static const SxClass HUE = { .name = "hue strip", .paint = hue_paint, .press = hue_press, .drag = hue_at };

static SxWidget *part_new(SxWindow *win, const SxClass *cls, Picker *p)
{
    Part *pt = calloc(1, sizeof *pt);
    pt->base.cls = cls;
    pt->base.visible = 1;
    pt->p = p;
    sx_window_add(win, &pt->base);
    return &pt->base;
}

/* ---- the window ---- */
static void on_field(SxWidget *w, void *data)
{
    const char *t = sx_entry_get(w);
    if (strlen(t) == 7)
        set_hex(data, t, 1);
}

static void on_box(SxWidget *w, void *data)
{
    Picker *p = data;
    for (int i = 0; i < N_THEME + N_PRESETS; i++)
        if (p->boxes[i] == w && p->box_color[i][0])
            set_hex(p, p->box_color[i], 0);
}

static void picker_paint(SxWindow *pw, SxCanvas *c, void *data)
{
    (void) data;
    SxTheme *t = &pw->app->theme;
    sx_fill(c, &t->border, 0, 0, pw->w, pw->h);
    sx_fill(c, &t->sidebar, 1, 1, pw->w - 2, pw->h - 2);
}

/* sizes at scale 1 */
enum { PAD = 10, SQ_W = 220, SQ_H = 160, STRIP = 22, BOX = 22, GAP = 6 };

static void picker_layout(SxWindow *pw, void *data)
{
    Picker *p = data;
    SxApp *a = pw->app;
    int pad = sx_px(a, PAD), gap = sx_px(a, GAP), box = sx_px(a, BOX), ch = sx_control_height(a);
    sx_widget_place(p->sv, pad, pad, sx_px(a, SQ_W), sx_px(a, SQ_H));
    sx_widget_place(p->hue, pad + sx_px(a, SQ_W) + gap, pad, sx_px(a, STRIP), sx_px(a, SQ_H));
    int y = pad + sx_px(a, SQ_H) + gap, fw, fh;
    sx_widget_size(p->field, &fw, &fh);
    sx_widget_place(p->field, pad, y, fw, ch);
    sx_widget_place(p->now, pad + fw + gap, y, ch, ch);
    y += ch + gap;
    for (int i = 0; i < N_THEME + N_PRESETS; i++) {
        int row = i / N_THEME, col = i % N_THEME;
        sx_widget_place(p->boxes[i], pad + col * (box + gap), y + row * (box + gap), box, box);
    }
}

static void picker_gone(SxWindow *pw, void *data)
{
    (void) pw;
    free(data);
}

void sx_color_pick(SxApp *app, int x, int y, const char *hex, void (*picked)(const char *hex, void *data), void *data)
{
    Picker *p = calloc(1, sizeof *p);
    p->picked = picked;
    p->data = data;
    p->h = 0, p->s = 0, p->v = 0;
    int pad = sx_px(app, PAD), gap = sx_px(app, GAP), box = sx_px(app, BOX), ch = sx_control_height(app);
    int w = 2 * pad + sx_px(app, SQ_W) + gap + sx_px(app, STRIP);
    int h = 2 * pad + sx_px(app, SQ_H) + gap + ch + gap + 2 * box + gap;
    p->win = sx_popup_new(app, x, y, w, h, picker_paint, NULL, p);
    if (!p->win) {
        free(p);
        return;
    }
    p->sv = part_new(p->win, &SV, p);
    p->hue = part_new(p->win, &HUE, p);
    p->field = sx_entry_new(p->win, "", "#rrggbb");
    sx_entry_chars(p->field, 8);
    sx_entry_live(p->field, 1);
    sx_widget_on_change(p->field, on_field, p);
    p->now = sx_swatch_new(p->win);
    for (int i = 0; i < N_THEME + N_PRESETS; i++) {
        p->boxes[i] = sx_swatch_new(p->win);
        const char *c = i < N_THEME ? sx_theme_get(THEME_ROLES[i]) : PRESETS[i - N_THEME];
        XColor xc;
        if (c && XParseColor(app->dpy, app->cmap, c, &xc))
            snprintf(p->box_color[i], sizeof p->box_color[i], "#%02x%02x%02x", xc.red >> 8, xc.green >> 8,
                     xc.blue >> 8);
        sx_swatch_set(p->boxes[i], p->box_color[i]);
        sx_widget_on_change(p->boxes[i], on_box, p);
    }
    p->win->layout = picker_layout;
    p->win->on_destroy = picker_gone;
    /* start from the colour there is, without telling anyone: nothing changed yet */
    double r, g, b;
    if (parse_hex(hex, &r, &g, &b))
        rgb_hsv(r, g, b, &p->h, &p->s, &p->v);
    void (*keep)(const char *, void *) = p->picked;
    p->picked = NULL;
    changed(p, 0);
    p->picked = keep;
    sx_window_relayout(p->win);
    sx_window_focus(p->win, p->field);
}
