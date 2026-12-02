/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The colour wheel (show where Mono, Analogous … come from). A ring of every hue,
 * red at the top, going round clockwise; on it a dot for each of the three colours, in its own
 * colour, with thin lines between them: complementary is a line across, triadic a triangle,
 * analogous three neighbours.
 *
 *   sx_wheel_new(win)                 the widget (200 px at scale 1)
 *   sx_wheel_set(w, colors)           the three colours ("#rrggbb"), dots where their hues are
 *   sx_wheel_moved(w, &which, out)    after its on_change: which dot was dragged (0 yours, 1, 2)
 *                                     and its colour now (same saturation and lightness, new hue)
 *
 * Press on a dot and drag it round; a press on the ring elsewhere takes dot 1 (yours) there. The
 * wheel says only where a colour sits round the wheel; how light it comes out is the tone's. */
#include "slynx.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    SxWidget base;
    SxImage *ring;
    int ring_px;                    /* the size it was made for */
    char col[3][8];
    double hue[3];
    int has;
    int which;                      /* the dot being dragged, -1 none */
} Wheel;

static void geometry(SxWidget *w, double *cx, double *cy, double *ro, double *ri)
{
    int d = w->w < w->h ? w->w : w->h;
    *cx = w->x + d / 2.0;           /* at the left, like every control */
    *cy = w->y + w->h / 2.0;
    *ro = d / 2.0 - 1;
    *ri = *ro * 0.70;
}

/* hue h (degrees, 0 at the top, clockwise) as pure colour, ARGB */
static uint32_t hue_argb(double h, double alpha)
{
    double hh = fmod(h, 360) / 60, x = 1 - fabs(fmod(hh, 2) - 1), r = 0, g = 0, b = 0;
    switch ((int) hh) {
    case 0: r = 1, g = x; break;
    case 1: r = x, g = 1; break;
    case 2: g = 1, b = x; break;
    case 3: g = x, b = 1; break;
    case 4: r = x, b = 1; break;
    default: r = 1, b = x; break;
    }
    unsigned A = (unsigned) lround(alpha * 255);
    /* premultiplied, as XRender takes it */
    return A << 24 | (unsigned) lround(r * alpha * 255) << 16 | (unsigned) lround(g * alpha * 255) << 8 |
           (unsigned) lround(b * alpha * 255);
}

static void make_ring(Wheel *wh, int d)
{
    if (wh->ring && wh->ring_px == d)
        return;
    if (wh->ring)
        sx_image_free(wh->ring);
    uint32_t *px = calloc((size_t) d * d, sizeof *px);
    double c = d / 2.0, ro = d / 2.0 - 1, ri = ro * 0.70;
    for (int y = 0; y < d; y++)
        for (int x = 0; x < d; x++) {
            double dx = x + 0.5 - c, dy = y + 0.5 - c, r = sqrt(dx * dx + dy * dy);
            double a = fmin(1, fmin(ro - r + 0.5, r - ri + 0.5));     /* soft edges */
            if (a <= 0)
                continue;
            double h = atan2(dx, -dy) * 180 / M_PI;                   /* 0 at the top, clockwise */
            px[y * d + x] = hue_argb(h < 0 ? h + 360 : h, a);
        }
    wh->ring = sx_image_new(wh->base.win->app, px, d, d);
    wh->ring_px = d;
    free(px);
}

static void dot_at(SxWidget *w, double hue, double *x, double *y)
{
    double cx, cy, ro, ri;
    geometry(w, &cx, &cy, &ro, &ri);
    double r = (ro + ri) / 2, t = hue * M_PI / 180;
    *x = cx + r * sin(t);
    *y = cy - r * cos(t);
}

static void wheel_paint(SxWidget *w, SxCanvas *c)
{
    Wheel *wh = (Wheel *) w;
    SxApp *a = w->win->app;
    int d = w->w < w->h ? w->w : w->h;
    if (d < 20)
        return;
    make_ring(wh, d);
    sx_image_draw(c, wh->ring, w->x, w->y + (w->h - d) / 2, d, d);
    if (!wh->has)
        return;
    double x[3], y[3];
    for (int i = 0; i < 3; i++)
        dot_at(w, wh->hue[i], &x[i], &y[i]);
    for (int i = 0; i < 3; i++)                 /* the shape: a line, a triangle … */
        sx_line(c, &a->theme.fg, x[i], y[i], x[(i + 1) % 3], y[(i + 1) % 3], sx_px(a, 1));
    double r = sx_px(a, 8);
    for (int i = 2; i >= 0; i--) {              /* yours (the accent) on top, bigger, a thick ring */
        XftColor col;
        double ri = i ? r : r * 1.3;
        sx_circle(c, &a->theme.fg, x[i], y[i], ri + sx_px(a, i ? 2 : 4));
        if (XftColorAllocName(a->dpy, a->visual, a->cmap, wh->col[i], &col)) {
            sx_circle(c, &col, x[i], y[i], ri);
            XftColorFree(a->dpy, a->visual, a->cmap, &col);
        }
    }
}

static void wheel_size(SxWidget *w, int *width, int *height)
{
    *width = *height = sx_px(w->win->app, 200);
}

static void wheel_drag(SxWidget *w, int x, int y)
{
    Wheel *wh = (Wheel *) w;
    if (wh->which < 0 || !wh->has)
        return;
    double cx, cy, ro, ri;
    geometry(w, &cx, &cy, &ro, &ri);
    double h = atan2(x + w->x - cx, -(y + w->y - cy)) * 180 / M_PI;
    if (h < 0)
        h += 360;
    char out[8];
    if (!sx_color_at_hue(wh->col[wh->which], h, out))
        return;
    memcpy(wh->col[wh->which], out, 8);
    wh->hue[wh->which] = h;
    sx_widget_redraw(w);
    sx_widget_changed(w);
}

static void wheel_press(SxWidget *w, int x, int y, int button)
{
    Wheel *wh = (Wheel *) w;
    if (button != Button1 || !wh->has)
        return;
    double best = sx_px(w->win->app, 14), px, py;
    wh->which = -1;
    for (int i = 0; i < 3; i++) {
        dot_at(w, wh->hue[i], &px, &py);
        double dist = hypot(x + w->x - px, y + w->y - py);
        if (dist <= best)
            best = dist, wh->which = i;
    }
    if (wh->which < 0) {                        /* on the ring elsewhere: your colour goes there */
        double cx, cy, ro, ri;
        geometry(w, &cx, &cy, &ro, &ri);
        double r = hypot(x + w->x - cx, y + w->y - cy);
        if (r < ri - sx_px(w->win->app, 4) || r > ro + sx_px(w->win->app, 4))
            return;
        wh->which = 0;
    }
    wheel_drag(w, x, y);
}

static void wheel_release(SxWidget *w, int x, int y, int inside)
{
    (void) x; (void) y; (void) inside;
    ((Wheel *) w)->which = -1;
}

static void wheel_destroy(SxWidget *w)
{
    Wheel *wh = (Wheel *) w;
    if (wh->ring)
        sx_image_free(wh->ring);
}

static const SxClass WHEEL = { .name = "wheel", .paint = wheel_paint, .size = wheel_size, .press = wheel_press,
                               .drag = wheel_drag, .release = wheel_release, .destroy = wheel_destroy };

SxWidget *sx_wheel_new(SxWindow *win)
{
    Wheel *wh = calloc(1, sizeof *wh);
    wh->base.cls = &WHEEL;
    wh->base.visible = 1;
    wh->which = -1;
    sx_window_add(win, &wh->base);
    return &wh->base;
}

void sx_wheel_set(SxWidget *w, const char colors[3][8])
{
    Wheel *wh = (Wheel *) w;
    wh->has = 1;
    for (int i = 0; i < 3; i++) {
        if (i == wh->which)                     /* being dragged: the hand leads, the others follow */
            continue;
        memcpy(wh->col[i], colors[i], 8);
        if (!sx_color_hue(colors[i], &wh->hue[i]))
            wh->has = 0;
    }
    sx_widget_redraw(w);
}

int sx_wheel_moved(SxWidget *w, int *which, char out[8])
{
    Wheel *wh = (Wheel *) w;
    if (wh->which < 0)
        return 0;
    *which = wh->which;
    memcpy(out, wh->col[wh->which], 8);
    return 1;
}
