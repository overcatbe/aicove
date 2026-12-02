/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A theme preview: a theme, small. A desktop (its colour or gradient), a window on it with title
 * bar, sidebar, a field with the keyboard focus, buttons, text and quieter text, danger and fine,
 * and a terminal; the wallpaper over the desktop, as strong as the theme says; the window's shadow when
 * the theme has shadows on (fades can't show in a still picture). It shows the live theme (and changes the moment a colour does), or a saved one
 * (sx_preview_set_file). */
#include "slynx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
    SxWidget base;
    SxThemeFile *file;              /* a saved theme, or NULL: the live one */
    SxImage *wall;                  /* its wallpaper, read for this size; again when path or size change */
    char wall_path[1024];
    int wall_w, wall_h;
} Preview;

static const char *get(Preview *pv, const char *name)
{
    return pv->file ? sx_theme_file_get(pv->file, name) : sx_theme_get(name);
}

/* a role's colour, by name */
static XftColor role(Preview *pv, const char *name)
{
    SxApp *a = pv->base.win->app;
    const char *v = get(pv, name);
    XftColor c;
    if (!v || !XftColorAllocName(a->dpy, a->visual, a->cmap, v, &c))
        c = a->theme.fg;
    return c;
}

static XRenderColor solid(XftColor c)
{
    XRenderColor rc = c.color;
    rc.alpha = 0xffff;
    return rc;
}

static void paint(SxWidget *w, SxCanvas *c)
{
    Preview *pv = (Preview *) w;
    SxApp *a = w->win->app;
    Display *d = a->dpy;
    XftColor bg = role(pv, "background"), surface = role(pv, "surface"), sidebar = role(pv, "background-dark");
    XftColor fg = role(pv, "foreground"), dim = role(pv, "dim"), disabled = role(pv, "disabled");
    XftColor accent = role(pv, "accent"), border = role(pv, "border"), focus = role(pv, "focus");
    XftColor danger = role(pv, "danger"), ok = role(pv, "ok");
    /* text on the accent: dark or white, whichever reads (as the theme works it out) */
    double lum = (0.2126 * accent.color.red + 0.7152 * accent.color.green + 0.0722 * accent.color.blue) / 65535.0;
    XftColor accent_text;
    XftColorAllocName(d, a->visual, a->cmap, lum > 0.55 ? "#101014" : "#ffffff", &accent_text);
    const char *rv = get(pv, "radius");
    int r = sx_px(a, rv ? atoi(rv) : 3), u = sx_px(a, 1) > 0 ? sx_px(a, 1) : 1;
    sx_canvas_clip(c, w->x, w->y, w->w, w->h);

    /* the desktop */
    XRenderColor from = solid(role(pv, "desktop"));
    const char *mode = get(pv, "desktop-mode");
    if (mode && !strcmp(mode, "gradient")) {
        XRenderColor to = solid(role(pv, "desktop-to"));
        const char *dir = get(pv, "desktop-direction");
        int across = dir && !strcmp(dir, "horizontal");
        XLinearGradient lg = { { 0, 0 }, { XDoubleToFixed(across ? w->w : 0), XDoubleToFixed(across ? 0 : w->h) } };
        XFixed stops[2] = { XDoubleToFixed(0), XDoubleToFixed(1) };
        XRenderColor cols[2] = { from, to };
        Picture g = XRenderCreateLinearGradient(d, &lg, stops, cols, 2);
        XRenderComposite(d, PictOpSrc, g, None, c->pic, 0, 0, 0, 0, w->x, w->y, (unsigned) w->w, (unsigned) w->h);
        XRenderFreePicture(d, g);
    } else {
        XRenderFillRectangle(d, PictOpSrc, c->pic, &from, w->x, w->y, (unsigned) w->w, (unsigned) w->h);
    }
    {                               /* the wallpaper over it */
        const char *wp = get(pv, "desktop-picture"), *sv = get(pv, "desktop-picture-strength");
        int strength = sv && *sv ? atoi(sv) : 100;
        if (!wp)
            wp = "";
        if (strcmp(wp, pv->wall_path) || pv->wall_w != w->w || pv->wall_h != w->h) {
            if (pv->wall)
                sx_image_free(pv->wall);
            pv->wall = *wp ? sx_image_load_cover(a, wp, w->w, w->h) : NULL;
            snprintf(pv->wall_path, sizeof pv->wall_path, "%s", wp);
            pv->wall_w = w->w, pv->wall_h = w->h;
        }
        sx_image_cover(pv->wall, c->pic, w->x, w->y, w->w, w->h, strength > 100 ? 100 : strength);
    }

    /* a window */
    XftFont *f = a->font_small;
    int fh = sx_font_height(f), pad = sx_px(a, 8);
    int wx = w->x + w->w / 14, wy = w->y + w->h / 9, ww = w->w * 9 / 14, wh = w->h * 7 / 9;
    int th = fh + pad;
    {                               /* its shadow, when the theme has them: like slynx-wm's, small */
        const char *sv = get(pv, "shadows");
        if (sv && (!strcasecmp(sv, "on") || !strcasecmp(sv, "yes") || !strcasecmp(sv, "true") ||
                   !strcmp(sv, "1"))) {
            /* rings a pixel apart, the inner ones darker: together they fade out from the window's
             * edge the way slynx-wm's does (smoothstep, to nothing), corners rounded off by leaving
             * them out. dark(e): how dark it is e pixels out. */
            int R = sx_px(a, 10) > 3 ? sx_px(a, 10) : 3, dy = sx_px(a, 2);
            int x0 = wx - u, y0 = wy - u + dy, x1 = wx + ww + u, y1 = wy + wh + u + dy;
            for (int e = R; e >= 1; e--) {
                double t0 = 1 - (double) (e - 1) / R, t1 = 1 - (double) e / R;
                double d0 = 0.22 * t0 * t0 * (3 - 2 * t0), d1 = 0.22 * t1 * t1 * (3 - 2 * t1);
                double k = 1 - (1 - d0) / (1 - d1);     /* this ring's share, over the ones outside it */
                XRenderColor ink = { 0, 0, 0, (unsigned short) (0xffff * k) };
                int cr = e / 2 + 1;     /* the ring's outline, its corners cut: three parts, no overlap */
                unsigned wide = (unsigned) (x1 - x0 + 2 * e), narrow = (unsigned) (x1 - x0 + 2 * (e - cr));
                XRenderFillRectangle(d, PictOpOver, c->pic, &ink, x0 - e + cr, y0 - e, narrow, (unsigned) cr);
                XRenderFillRectangle(d, PictOpOver, c->pic, &ink, x0 - e, y0 - e + cr, wide,
                                     (unsigned) (y1 - y0 + 2 * (e - cr)));
                XRenderFillRectangle(d, PictOpOver, c->pic, &ink, x0 - e + cr, y1 + e - cr, narrow, (unsigned) cr);
            }
        }
    }
    sx_fill(c, &border, wx - u, wy - u, ww + 2 * u, wh + 2 * u);
    sx_fill(c, &surface, wx, wy, ww, th);                           /* title bar */
    sx_text(c, f, &fg, wx + pad, wy + pad / 2, "slynxsys");
    sx_fill(c, &bg, wx, wy + th, ww, wh - th);
    int sb = ww / 4;
    sx_fill(c, &sidebar, wx, wy + th, sb, wh - th);                /* sidebar */
    const char *items[] = { _("Appearance"), _("Fonts"), _("Terminal") };
    for (int i = 0; i < 3; i++) {
        int iy = wy + th + pad + i * (fh + pad);
        if (i == 0) {
            XftColor tint;
            sx_color_mix(a, &sidebar, &accent, 14, &tint);
            sx_fill(c, &tint, wx, iy - pad / 4, sb, fh + pad / 2);
            sx_fill(c, &accent, wx, iy - pad / 4, sx_px(a, 3), fh + pad / 2);
        }
        sx_text(c, f, &fg, wx + pad, iy, items[i]);
    }
    /* the page: a heading, a field with the focus, buttons, text */
    int px = wx + sb + pad, py = wy + th + pad, pw = ww - sb - 2 * pad;
    sx_text(c, a->font, &fg, px, py, _("Appearance"));
    py += sx_font_height(a->font) + pad / 2;
    sx_text(c, f, &dim, px, py, _("quieter text, a hint"));
    py += fh + pad;
    int fw = pw * 2 / 3, ch = fh + pad;
    sx_rrect_border(c, &surface, &focus, px, py, fw, ch, r, 2 * u);
    sx_text(c, f, &fg, px + pad / 2, py + pad / 2, _("a field"));
    py += ch + pad;
    int bw = sx_text_width(a, f, _("Apply")) + 2 * pad;
    sx_rrect(c, &accent, px + pw - bw, py, bw, ch, r);
    sx_text(c, f, &accent_text, px + pw - bw + pad, py + pad / 2, _("Apply"));
    int b2 = sx_text_width(a, f, _("Revert")) + 2 * pad;
    sx_rrect_border(c, &surface, &border, px + pw - bw - pad - b2, py, b2, ch, r, u);
    sx_text(c, f, &fg, px + pw - bw - pad - b2 + pad, py + pad / 2, _("Revert"));
    double dr = fh / 3.0;
    sx_circle(c, &danger, px + dr, py + ch / 2.0, dr);
    sx_circle(c, &ok, px + 3.5 * dr, py + ch / 2.0, dr);
    py += ch + pad;
    sx_text(c, f, &disabled, px, py, _("switched off"));

    /* a terminal, lower right */
    XftColor tbg = role(pv, "terminal-background"), tfg = role(pv, "terminal-foreground");
    int tx = wx + ww - ww / 8, ty = wy + wh * 4 / 5, tw = w->x + w->w - tx - w->w / 20, tth = w->y + w->h - ty - w->h / 30;
    sx_fill(c, &border, tx - u, ty - u, tw + 2 * u, tth + 2 * u);
    sx_fill(c, &surface, tx, ty, tw, th);
    sx_text(c, f, &dim, tx + pad, ty + pad / 2, "slynxterm");
    sx_fill(c, &tbg, tx, ty + th, tw, tth - th);
    sx_text(c, f, &tfg, tx + pad / 2, ty + th + pad / 2, "$ ls ~/Projects");
    sx_text(c, f, &accent, tx + pad / 2, ty + th + pad / 2 + fh, "slynx");
    sx_canvas_unclip(c);
}

static void size(SxWidget *w, int *width, int *height)
{
    *width = sx_px(w->win->app, 520);
    *height = sx_px(w->win->app, 240);
}

static void destroy(SxWidget *w)
{
    sx_theme_file_free(((Preview *) w)->file);
    if (((Preview *) w)->wall)
        sx_image_free(((Preview *) w)->wall);
}

static const SxClass PREVIEW = { .name = "theme preview", .paint = paint, .size = size, .destroy = destroy };

SxWidget *sx_preview_new(SxWindow *win)
{
    Preview *pv = calloc(1, sizeof *pv);
    pv->base.cls = &PREVIEW;
    pv->base.visible = 1;
    sx_window_add(win, &pv->base);
    return &pv->base;
}

void sx_preview_set_file(SxWidget *w, const char *path)
{
    Preview *pv = (Preview *) w;
    sx_theme_file_free(pv->file);
    pv->file = path ? sx_theme_file_load(path) : NULL;
    sx_widget_redraw(w);
}
