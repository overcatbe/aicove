/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A whole palette from one colour: dark or light, and a colour harmony.
 *
 * The harmony picks the other hues around the colour wheel:
 *   monochromatic        only your hue
 *   analogous            its neighbours, 30° to each side
 *   complementary        the opposite one, 180°
 *   split-complementary  the two beside the opposite one, 150° and 210°
 *   triadic              three evenly spread, 120° and 240°
 *   tetradic             four, 90°, 180° and 270°
 *
 * Who gets what:
 *   colours 1, 2, 3                         the harmony's three: yours and two more
 *   background, surface, sidebar, border   grey, or with a hint of one of the three (tint);
 *                                           dark or light sets the steps
 *   foreground, dim, disabled               the same hint; checked for contrast against the
 *                                           background (WCAG: text at least 4.5 : 1, dim 3 : 1)
 *   accent                                  colour 1, made lighter or darker until it stands
 *                                           out from the background (at least 3 : 1)
 *   focus                                   colour 2, the same way
 *   desktop gradient                        from colour 2 to colour 3
 *   danger, ok                              red and green stay red and green (people read them as
 *                                           warnings), only matched to the palette's lightness
 * Colours are worked out in HSL: hue, saturation, lightness. */
#include "slynx.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

const char *const SX_HARMONIES[SX_N_HARMONIES] = {
    "monochromatic", "analogous", "complementary", "split-complementary", "triadic", "tetradic",
};

/* ---- HSL ↔ RGB, all 0 … 1 (hue in degrees) ---- */
static double hue_part(double p, double q, double t)
{
    if (t < 0)
        t += 1;
    if (t > 1)
        t -= 1;
    if (t < 1.0 / 6)
        return p + (q - p) * 6 * t;
    if (t < 1.0 / 2)
        return q;
    if (t < 2.0 / 3)
        return p + (q - p) * (2.0 / 3 - t) * 6;
    return p;
}

static void hsl_rgb(double h, double s, double l, double *r, double *g, double *b)
{
    h = fmod(fmod(h, 360) + 360, 360) / 360;
    if (s <= 0) {
        *r = *g = *b = l;
        return;
    }
    double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
    *r = hue_part(p, q, h + 1.0 / 3);
    *g = hue_part(p, q, h);
    *b = hue_part(p, q, h - 1.0 / 3);
}

static void rgb_hsl(double r, double g, double b, double *h, double *s, double *l)
{
    double mx = fmax(r, fmax(g, b)), mn = fmin(r, fmin(g, b)), d = mx - mn;
    *l = (mx + mn) / 2;
    *s = d <= 0 ? 0 : d / (1 - fabs(2 * *l - 1));
    *h = 0;
    if (d <= 0)
        return;
    if (mx == r) *h = 60 * fmod((g - b) / d, 6);
    else if (mx == g) *h = 60 * ((b - r) / d + 2);
    else *h = 60 * ((r - g) / d + 4);
    if (*h < 0)
        *h += 360;
}

static int parse(const char *hex, double *r, double *g, double *b)
{
    unsigned v;
    if (!hex || strlen(hex) != 7 || hex[0] != '#' || sscanf(hex + 1, "%6x", &v) != 1)
        return 0;
    *r = (v >> 16 & 0xff) / 255.0, *g = (v >> 8 & 0xff) / 255.0, *b = (v & 0xff) / 255.0;
    return 1;
}

static void put(char out[8], double h, double s, double l)
{
    double r, g, b;
    hsl_rgb(h, fmin(1, fmax(0, s)), fmin(1, fmax(0, l)), &r, &g, &b);
    snprintf(out, 8, "#%02x%02x%02x", (int) lround(r * 255), (int) lround(g * 255), (int) lround(b * 255));
}

/* ---- contrast, as WCAG measures it ---- */
static double channel(double c)
{
    return c <= 0.03928 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

static double luminance(double r, double g, double b)
{
    return 0.2126 * channel(r) + 0.7152 * channel(g) + 0.0722 * channel(b);
}

double sx_contrast(const char *a, const char *b)
{
    double r1, g1, b1, r2, g2, b2;
    if (!parse(a, &r1, &g1, &b1) || !parse(b, &r2, &g2, &b2))
        return 1;
    double la = luminance(r1, g1, b1), lb = luminance(r2, g2, b2);
    return (fmax(la, lb) + 0.05) / (fmin(la, lb) + 0.05);
}

/* make a colour lighter (on dark) or darker (on light) until it stands out enough */
static void standing_out(char out[8], double h, double s, double l, const char *bg, double ratio, int light)
{
    for (int i = 0; i < 60; i++) {
        put(out, h, s, l);
        if (sx_contrast(out, bg) >= ratio)
            return;
        l += light ? -0.02 : 0.02;
        if (l <= 0 || l >= 1)
            return;
    }
}

int sx_palette_make(const char *base, const char *const own[2], int light, int harmony, int tint, int depth,
                    SxPalette *p)
{
    double r, g, b, h, s, l;
    if (!parse(base, &r, &g, &b))
        return 0;
    rgb_hsl(r, g, b, &h, &s, &l);
    memset(p, 0, sizeof *p);

    /* the harmony's three colours: yours, and two more around the wheel */
    double hh[3] = { h, h, h }, ss[3] = { s, s, s }, ll[3] = { l, l, l };
    switch (harmony) {
    case 0:                                             /* monochromatic: lighter and darker */
        ss[1] = s * 0.85, ll[1] = fmin(0.85, l + 0.18);
        ss[2] = s * 0.9, ll[2] = fmax(0.18, l - 0.22);
        break;
    case 1: hh[1] = h - 30, hh[2] = h + 30; break;      /* analogous */
    case 2:                                             /* complementary: the opposite, and yours muted */
        hh[1] = h + 180;
        ss[2] = s * 0.4;
        break;
    case 3: hh[1] = h + 150, hh[2] = h + 210; break;    /* split-complementary */
    case 4: hh[1] = h + 120, hh[2] = h + 240; break;    /* triadic: a third round each */
    case 5: hh[1] = h + 180, hh[2] = h + 90; break;     /* tetradic: the opposite, a quarter round */
    }
    for (int i = 0; i < 3; i++) {
        double rr, gg, bb;
        if (i && own && own[i - 1] && parse(own[i - 1], &rr, &gg, &bb))
            rgb_hsl(rr, gg, bb, &hh[i], &ss[i], &ll[i]);    /* chosen by hand */
        hh[i] = fmod(fmod(hh[i], 360) + 360, 360);
        put(p->colors[i], hh[i], ss[i], ll[i]);
    }

    /* the near-greys: pure grey, or a hint of one of the three */
    double th = tint >= 0 && tint < 3 ? hh[tint] : h;
    double tint_s = tint >= 0 && tint < 3 ? fmin(ss[tint], light ? 0.14 : 0.20) : 0;
    if (!light) {
        put(p->sidebar, th, tint_s, 0.075);
        put(p->background, th, tint_s, 0.105);
        put(p->surface, th, tint_s, 0.145);
        put(p->border, th, tint_s * 0.8, 0.21);
    } else {
        put(p->sidebar, th, tint_s, 0.90);
        put(p->background, th, tint_s * 0.6, 0.965);
        put(p->surface, th, tint_s * 0.4, 0.995);
        put(p->border, th, tint_s, 0.82);
    }
    double ts = fmin(tint_s, 0.10);
    standing_out(p->foreground, th, ts, light ? 0.16 : 0.90, p->background, 7.0, light);
    standing_out(p->dim, th, ts, light ? 0.42 : 0.62, p->background, 3.2, light);
    put(p->disabled, th, ts * 0.6, light ? 0.70 : 0.36);

    /* colour 1 the accent, colour 2 the focus: each made to stand out from the background */
    standing_out(p->accent, hh[0], fmax(ss[0], 0.35), ll[0], p->background, 3.0, light);
    standing_out(p->focus, hh[1], fmax(ss[1], 0.45), ll[1], p->background, 3.0, light);

    /* red and green, at the palette's lightness */
    standing_out(p->danger, 4, 0.72, light ? 0.46 : 0.60, p->background, 3.0, light);
    standing_out(p->ok, 128, 0.42, light ? 0.38 : 0.52, p->background, 3.0, light);

    /* the desktop: from colour 2 to colour 3, calm enough to sit behind windows; depth (0 … 100)
     * says how far the gradient goes: 0 ends as light as it starts, 100 ends near black (dark)
     * or near white (light) */
    double dp = fmin(100, fmax(0, depth)) / 100.0;
    if (!light) {
        put(p->desktop, hh[1], fmin(fmax(ss[1], 0.3), 0.55), 0.30);
        put(p->desktop_to, hh[2], fmin(ss[2], 0.45), 0.30 - dp * 0.27);
    } else {
        put(p->desktop, hh[1], fmin(fmax(ss[1], 0.3), 0.50), 0.78);
        put(p->desktop_to, hh[2], fmin(ss[2], 0.40), 0.78 + dp * 0.19);
    }
    return 1;
}

/* the theme's three harmony colours now: worked out from theme-base, -tone, -harmony, -tint and
 * -depth when the theme is automatic; a custom one has none, so accent, focus and the desktop
 * stand in. For whoever colours things by the theme (icons). */
void sx_theme_harmony(char out[3][8])
{
    const char *mode = sx_theme_get("theme-mode");
    if (mode && !strcmp(mode, "auto")) {
        const char *tone = sx_theme_get("theme-tone"), *hv = sx_theme_get("theme-harmony");
        int harmony = 2;
        for (int i = 0; i < SX_N_HARMONIES; i++)
            if (hv && !strcmp(hv, SX_HARMONIES[i]))
                harmony = i;
        const char *tv = sx_theme_get("theme-tint"), *dv = sx_theme_get("theme-depth");
        int tint = tv && tv[0] >= '1' && tv[0] <= '3' ? tv[0] - '1' : -1;
        SxPalette p;
        const char *own[2] = { sx_theme_get("theme-color2"), sx_theme_get("theme-color3") };
        if (sx_palette_make(sx_theme_get("theme-base"), own, tone && !strcmp(tone, "light"), harmony, tint,
                            dv ? atoi(dv) : 70, &p)) {
            for (int i = 0; i < 3; i++)
                memcpy(out[i], p.colors[i], 8);
            return;
        }
    }
    const char *v[3] = { sx_theme_get("accent"), sx_theme_get("focus"), sx_theme_get("desktop") };
    for (int i = 0; i < 3; i++)
        snprintf(out[i], 8, "%.7s", v[i] && v[i][0] == '#' ? v[i] : "#808080");
}

/* a colour's hue (degrees, 0 red); 0 = not "#rrggbb" */
int sx_color_hue(const char *hex, double *hue)
{
    double r, g, b, s, l;
    if (!parse(hex, &r, &g, &b))
        return 0;
    rgb_hsl(r, g, b, hue, &s, &l);
    return 1;
}

/* the same colour at another hue: its saturation and lightness kept (the wheel turns it) */
int sx_color_at_hue(const char *hex, double hue, char out[8])
{
    double r, g, b, h, s, l;
    if (!parse(hex, &r, &g, &b))
        return 0;
    rgb_hsl(r, g, b, &h, &s, &l);
    put(out, fmod(fmod(hue, 360) + 360, 360), s, l);
    return 1;
}
