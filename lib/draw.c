/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Drawing. Everything lands on a canvas (a pixmap) first and is shown in one go, so nothing
 * flickers. Plain rectangles and text go through Xft; shapes with curves or slants go through
 * XRender as polygons, which it smooths (anti-aliases) for us. */
#include "slynx.h"
#include <math.h>
#include <string.h>

void sx_canvas_resize(SxCanvas *c, SxApp *app, Drawable like, int w, int h)
{
    if (c->pix && c->w == w && c->h == h)
        return;
    sx_canvas_free(c);
    c->app = app;
    c->w = w > 0 ? w : 1;
    c->h = h > 0 ? h : 1;
    if (c->argb && sx_argb_visual(app)) {      /* see-through: 32 bits, alpha on top */
        c->pix = XCreatePixmap(app->dpy, like, c->w, c->h, 32);
        c->xft = XftDrawCreate(app->dpy, c->pix, app->argb_visual, app->argb_cmap);
        c->pic = XRenderCreatePicture(app->dpy, c->pix, app->argb_format, 0, NULL);
    } else {
        c->argb = 0;
        c->pix = XCreatePixmap(app->dpy, like, c->w, c->h, app->depth);
        c->xft = XftDrawCreate(app->dpy, c->pix, app->visual, app->cmap);
        c->pic = XRenderCreatePicture(app->dpy, c->pix, app->format, 0, NULL);
    }
    c->gc = XCreateGC(app->dpy, c->pix, 0, NULL);
    c->n_clips = 0;
}

void sx_canvas_free(SxCanvas *c)
{
    if (!c->pix)
        return;
    XRenderFreePicture(c->app->dpy, c->pic);
    XFreeGC(c->app->dpy, c->gc);
    XftDrawDestroy(c->xft);
    XFreePixmap(c->app->dpy, c->pix);
    c->pix = 0;
}

void sx_canvas_show(SxCanvas *c, Window win)
{
    XCopyArea(c->app->dpy, c->pix, win, c->gc, 0, 0, c->w, c->h, 0, 0);
}

/* Everything drawn from now on lands only inside this rectangle: text through Xft, shapes through
 * XRender, so both get the same clip. Clips nest: a widget's clip inside a scroll region's stays
 * inside the region, and its unclip goes back to the region's, not to no clip at all. */
static void apply_clip(SxCanvas *c)
{
    if (!c->n_clips) {
        XftDrawSetClip(c->xft, None);
        XRenderPictureAttributes pa = { .clip_mask = None };
        XRenderChangePicture(c->app->dpy, c->pic, CPClipMask, &pa);
        return;
    }
    XRectangle *r = &c->clips[c->n_clips - 1];
    XftDrawSetClipRectangles(c->xft, 0, 0, r, 1);
    XRenderSetPictureClipRectangles(c->app->dpy, c->pic, 0, 0, r, 1);
}

void sx_canvas_clip(SxCanvas *c, int x, int y, int w, int h)
{
    int x1 = x, y1 = y, x2 = x + (w > 0 ? w : 0), y2 = y + (h > 0 ? h : 0);
    if (c->n_clips) {                       /* inside the one before */
        XRectangle *o = &c->clips[c->n_clips - 1];
        if (x1 < o->x) x1 = o->x;
        if (y1 < o->y) y1 = o->y;
        if (x2 > o->x + o->width) x2 = o->x + o->width;
        if (y2 > o->y + o->height) y2 = o->y + o->height;
    }
    if (c->n_clips == (int) (sizeof c->clips / sizeof c->clips[0]))
        c->n_clips--;                       /* too deep: the innermost is replaced */
    c->clips[c->n_clips++] = (XRectangle) { (short) x1, (short) y1, (unsigned short) (x2 > x1 ? x2 - x1 : 0),
                                            (unsigned short) (y2 > y1 ? y2 - y1 : 0) };
    apply_clip(c);
}

void sx_canvas_unclip(SxCanvas *c)
{
    if (c->n_clips)
        c->n_clips--;
    apply_clip(c);
}

void sx_fill(SxCanvas *c, const XftColor *col, int x, int y, int w, int h)
{
    if (w > 0 && h > 0)
        XftDrawRect(c->xft, col, x, y, w, h);
}

/* any polygon, smoothed: XRender fills it from a one-colour source through an 8-bit mask */
static void poly(SxCanvas *c, const XftColor *col, XPointDouble *pts, int n)
{
    Display *dpy = c->app->dpy;
    XRenderColor rc = col->color;
    rc.alpha = 0xffff;
    Picture src = XRenderCreateSolidFill(dpy, &rc);
    XRenderCompositeDoublePoly(dpy, PictOpOver, src, c->pic, XRenderFindStandardFormat(dpy, PictStandardA8),
                               0, 0, 0, 0, pts, n, 0);
    XRenderFreePicture(dpy, src);
}

/* a rectangle with rounded corners: four quarter circles joined by straight sides */
void sx_rrect(SxCanvas *c, const XftColor *col, int x, int y, int w, int h, int r)
{
    if (w <= 0 || h <= 0)
        return;
    if (r > w / 2)
        r = w / 2;
    if (r > h / 2)
        r = h / 2;
    if (r <= 0) {
        sx_fill(c, col, x, y, w, h);
        return;
    }
    enum { STEPS = 6 };               /* points per corner: plenty for 2–4 px */
    XPointDouble pts[4 * (STEPS + 1)];
    const double cx[4] = { x + w - r, x + w - r, x + r, x + r };   /* corner centres, clockwise */
    const double cy[4] = { y + r, y + h - r, y + h - r, y + r };   /* from the top right */
    int n = 0;
    for (int k = 0; k < 4; k++) {
        double a0 = -M_PI / 2 + k * M_PI / 2;
        for (int i = 0; i <= STEPS; i++) {
            double a = a0 + (M_PI / 2) * i / STEPS;
            pts[n].x = cx[k] + r * cos(a);
            pts[n].y = cy[k] + r * sin(a);
            n++;
        }
    }
    poly(c, col, pts, n);
}

void sx_rrect_border(SxCanvas *c, const XftColor *fill, const XftColor *border, int x, int y, int w, int h,
                     int r, int bw)
{
    if (bw <= 0) {
        sx_rrect(c, fill, x, y, w, h, r);
        return;
    }
    sx_rrect(c, border, x, y, w, h, r);
    sx_rrect(c, fill, x + bw, y + bw, w - 2 * bw, h - 2 * bw, r > bw ? r - bw : 0);
}

/* a rounded rectangle's outline as points (the same shape sx_rrect fills) */
static int rrect_points(XPointDouble *pts, double x, double y, double w, double h, double r)
{
    enum { STEPS = 6 };
    const double cx[4] = { x + w - r, x + w - r, x + r, x + r };
    const double cy[4] = { y + r, y + h - r, y + h - r, y + r };
    int n = 0;
    for (int k = 0; k < 4; k++) {
        double a0 = -M_PI / 2 + k * M_PI / 2;
        for (int i = 0; i <= STEPS; i++) {
            double a = a0 + (M_PI / 2) * i / STEPS;
            pts[n].x = cx[k] + r * cos(a);
            pts[n].y = cy[k] + r * sin(a);
            n++;
        }
    }
    return n;
}

/* top to bottom, from one colour to the other (each with its own alpha), in a rounded rectangle */
static void vgradient(SxCanvas *c, XRenderColor top, XRenderColor bottom, int x, int y, int w, int h, int r)
{
    if (w <= 0 || h <= 0)
        return;
    if (r > w / 2)
        r = w / 2;
    if (r > h / 2)
        r = h / 2;
    if (r < 0)
        r = 0;
    Display *dpy = c->app->dpy;
    /* a polygon's source lines up with its top edge (Render's trapezoids), so the gradient runs
     * from 0 to h, not from y */
    XLinearGradient g = { { 0, 0 }, { 0, XDoubleToFixed(h) } };
    XFixed stops[2] = { 0, XDoubleToFixed(1) };
    XRenderColor cols[2] = { top, bottom };
    Picture src = XRenderCreateLinearGradient(dpy, &g, stops, cols, 2);
    XPointDouble pts[4 * 7];
    int n = rrect_points(pts, x, y, w, h, r);
    XRenderCompositeDoublePoly(dpy, PictOpOver, src, c->pic, XRenderFindStandardFormat(dpy, PictStandardA8),
                               0, 0, 0, 0, pts, n, 0);
    XRenderFreePicture(dpy, src);
}

/* the theme's own lightest and darkest colours (they carry its tint): where 3D edges lean to */
static void theme_ends(SxApp *app, XRenderColor *light, XRenderColor *dark)
{
    SxTheme *t = &app->theme;
    const XftColor *all[] = { &t->bg, &t->surface, &t->sidebar, &t->fg, &t->border };
    long best_l = -1, best_d = 1L << 30;
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) {
        const XRenderColor *k = &all[i]->color;
        long lum = 299L * k->red + 587L * k->green + 114L * k->blue;
        if (lum > best_l)
            best_l = lum, *light = *k;
        if (lum < best_d)
            best_d = lum, *dark = *k;
    }
    /* a little further than the theme goes, so dark themes still get a highlight */
    light->red = (unsigned short) (light->red + (0xffff - light->red) / 3);
    light->green = (unsigned short) (light->green + (0xffff - light->green) / 3);
    light->blue = (unsigned short) (light->blue + (0xffff - light->blue) / 3);
    dark->red = (unsigned short) (dark->red * 2 / 3);
    dark->green = (unsigned short) (dark->green * 2 / 3);
    dark->blue = (unsigned short) (dark->blue * 2 / 3);
}

static XRenderColor toward(const XRenderColor *a, const XRenderColor *b, int pm, unsigned short alpha)
{
    XRenderColor o = {
        .red = (unsigned short) (a->red + ((int) b->red - a->red) * pm / 1000),
        .green = (unsigned short) (a->green + ((int) b->green - a->green) * pm / 1000),
        .blue = (unsigned short) (a->blue + ((int) b->blue - a->blue) * pm / 1000),
        .alpha = alpha,
    };
    return o;
}

/* the 3D look, soft and tinted (theme "bevel", in percent; nothing at 0, flat): the area inside a
 * control's border gets a gentle gradient, lighter at the top for a raised one (a button), the
 * other way round for a sunken one (a field, a pressed button). Just the gradient: an edge line
 * along the top only thickened the control's own border (same colour, right next to it). */
void sx_bevel(SxCanvas *c, SxApp *app, const XftColor *base, int x, int y, int w, int h, int r, int sunken)
{
    int pct = app->theme.bevel;
    if (pct <= 0 || w <= 0 || h <= 0)
        return;
    /* per mille of the way to the theme's ends: the strength's percent × 0.6 (toned down 60 %
     * from the first try, as the old glow) */
    int pm = pct * 6;
    XRenderColor L, D, b = base->color;
    theme_ends(app, &L, &D);
    XRenderColor hi = toward(&b, &L, pm, 0xffff), lo = toward(&b, &D, pm, 0xffff);
    vgradient(c, sunken ? lo : hi, sunken ? hi : lo, x, y, w, h, r);
}

void sx_triangle(SxCanvas *c, const XftColor *col, double x1, double y1, double x2, double y2, double x3, double y3)
{
    XPointDouble pts[3] = { { x1, y1 }, { x2, y2 }, { x3, y3 } };
    poly(c, col, pts, 3);
}

void sx_circle(SxCanvas *c, const XftColor *col, double cx, double cy, double radius)
{
    enum { N = 40 };
    XPointDouble pts[N];
    for (int i = 0; i < N; i++) {
        double a = 2 * M_PI * i / N;
        pts[i].x = cx + radius * cos(a);
        pts[i].y = cy + radius * sin(a);
    }
    poly(c, col, pts, N);
}

/* a line of some width: a thin rectangle turned along it */
void sx_line(SxCanvas *c, const XftColor *col, double x1, double y1, double x2, double y2, double width)
{
    double dx = x2 - x1, dy = y2 - y1, len = sqrt(dx * dx + dy * dy);
    if (len <= 0)
        return;
    double nx = -dy / len * width / 2, ny = dx / len * width / 2;
    XPointDouble pts[4] = {
        { x1 + nx, y1 + ny }, { x2 + nx, y2 + ny }, { x2 - nx, y2 - ny }, { x1 - nx, y1 - ny },
    };
    poly(c, col, pts, 4);
}

/* Xft draws on the baseline (where the letters stand); widgets think in boxes, so take the top */
/* with fallback fonts for characters the font lacks (text.c) */
void sx_text_n(SxCanvas *c, XftFont *f, const XftColor *col, int x, int y, const char *s, int len)
{
    sx_text_draw(c, f, col, x, y, s, len);
}

void sx_text(SxCanvas *c, XftFont *f, const XftColor *col, int x, int y, const char *s)
{
    sx_text_n(c, f, col, x, y, s, (int) strlen(s));
}

int sx_text_width_n(SxApp *app, XftFont *f, const char *s, int len)
{
    return sx_text_measure(app, f, s, len);
}

int sx_text_width(SxApp *app, XftFont *f, const char *s)
{
    return sx_text_width_n(app, f, s, (int) strlen(s));
}

int sx_font_height(XftFont *f)
{
    return f->ascent + f->descent;
}

/* s in room pixels: whole, or its start … its end (a file's number and ending stay: "holid…2024.jpg") */
void sx_text_fit_middle(SxApp *app, XftFont *f, const char *s, int room, char *out, size_t n)
{
    if (sx_text_width(app, f, s) <= room) {
        snprintf(out, n, "%s", s);
        return;
    }
    size_t len = strlen(s);
    for (size_t keep = len; keep > 0; keep--) {
        size_t head = (keep + 1) / 2, tail = keep - head;
        while (head > 0 && (s[head] & 0xC0) == 0x80)     /* whole characters only */
            head--;
        size_t from = len - tail;
        while (from < len && (s[from] & 0xC0) == 0x80)
            from++;
        snprintf(out, n, "%.*s…%s", (int) head, s, s + from);
        if (sx_text_width(app, f, out) <= room)
            return;
    }
    snprintf(out, n, "…");
}

void sx_text_fit(SxApp *app, XftFont *f, const char *s, int room, char *out, size_t n)
{
    snprintf(out, n, "%s", s);
    if (sx_text_width(app, f, out) <= room)
        return;
    int len = (int) strlen(out), dots = sx_text_width(app, f, "…");
    while (len > 0 && sx_text_width_n(app, f, out, len) + dots > room) {
        len--;
        while (len > 0 && ((unsigned char) out[len] & 0xC0) == 0x80)    /* not inside a character */
            len--;
    }
    snprintf(out + len, n - (size_t) len, "…");
}
