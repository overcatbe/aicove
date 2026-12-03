/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* AIcove outside slynx: its look follows the desktop it runs on. Read without GTK or Qt:
 *
 *   the GTK theme's name and the font   XSETTINGS first (XFCE, MATE, Cinnamon tell them live),
 *                                       else ~/.config/gtk-3.0/settings.ini
 *   its colours                         the theme's gtk-3.0/gtk.css (or gtk-dark.css): its
 *                                       @define-color theme_bg_color, theme_fg_color,
 *                                       theme_selected_bg_color …, @references, shade(), mix(),
 *                                       alpha() and @import of the theme's own files
 *   KDE                                 ~/.config/kdeglobals ([Colors:Window], [Colors:Selection],
 *                                       font=) in a KDE session
 *   Adwaita                             GTK's own, built into GTK (no file): its colours are here
 *
 * The result is a theme in the theme file's words (background, foreground, accent, font …), which
 * theme.c reads like any other. A theme packed into a gtk.gresource can't be read: Adwaita's
 * colours then, the font still the desktop's. */
#define _GNU_SOURCE
#include "slynx.h"
#include <X11/Xatom.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
    double r, g, b;                 /* 0 … 1 */
} Rgb;

/* ---- XSETTINGS: what the desktop's settings daemon publishes (Net/ThemeName, Gtk/FontName) ---- */
static unsigned rd32(const unsigned char *p, int msb)
{
    return msb ? (unsigned) p[0] << 24 | (unsigned) p[1] << 16 | (unsigned) p[2] << 8 | p[3]
               : (unsigned) p[3] << 24 | (unsigned) p[2] << 16 | (unsigned) p[1] << 8 | p[0];
}

static unsigned rd16(const unsigned char *p, int msb)
{
    return msb ? (unsigned) p[0] << 8 | p[1] : (unsigned) p[1] << 8 | p[0];
}

static int xsettings_string(Display *dpy, int screen, const char *want, char *out, size_t n)
{
    if (!dpy)
        return 0;
    char sel[32];
    snprintf(sel, sizeof sel, "_XSETTINGS_S%d", screen);
    Window owner = XGetSelectionOwner(dpy, XInternAtom(dpy, sel, False));
    if (owner == None)
        return 0;
    Atom prop = XInternAtom(dpy, "_XSETTINGS_SETTINGS", False), type;
    int fmt;
    unsigned long count, after;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, owner, prop, 0, 1 << 16, False, AnyPropertyType, &type, &fmt, &count, &after,
                           &data) != Success || !data || fmt != 8 || count < 12) {
        if (data)
            XFree(data);
        return 0;
    }
    int msb = data[0] == 1, found = 0;
    unsigned nset = rd32(data + 8, msb);
    size_t at = 12;
    for (unsigned i = 0; i < nset && at + 8 <= count && !found; i++) {
        int kind = data[at];
        unsigned nl = rd16(data + at + 2, msb);
        size_t name_at = at + 4;
        at = name_at + ((nl + 3) & ~3u) + 4;            /* the name, padded, then its serial */
        if (at > count)
            break;
        int match = nl == strlen(want) && !memcmp(data + name_at, want, nl);
        if (kind == 0) {                                /* a number */
            at += 4;
        } else if (kind == 1) {                         /* a string */
            if (at + 4 > count)
                break;
            unsigned sl = rd32(data + at, msb);
            if (at + 4 + sl > count)
                break;
            if (match) {
                snprintf(out, n, "%.*s", (int) sl, (const char *) data + at + 4);
                found = 1;
            }
            at += 4 + ((sl + 3) & ~3u);
        } else if (kind == 2) {                         /* a colour */
            at += 8;
        } else {
            break;
        }
    }
    XFree(data);
    return found;
}

/* ---- small files ---- */
static char *slurp(const char *path, size_t limit)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return NULL;
    char *buf = malloc(limit + 1);
    size_t got = buf ? fread(buf, 1, limit, f) : 0;
    fclose(f);
    if (!buf)
        return NULL;
    buf[got] = 0;
    return buf;
}

/* "key = value" (or key=value) in an ini file's [section] (NULL: any) */
static int ini_get(const char *path, const char *section, const char *key, char *out, size_t n)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    char line[1024], cur[128] = "";
    int found = 0;
    while (!found && fgets(line, sizeof line, f)) {
        char *l = sx_trim(line);
        if (*l == '[') {
            char *e = strchr(l, ']');
            if (e)
                *e = 0;
            snprintf(cur, sizeof cur, "%s", l + 1);
            continue;
        }
        char *eq = strchr(l, '=');
        if (!eq || *l == '#' || *l == ';')
            continue;
        *eq = 0;
        if ((!section || !strcmp(cur, section)) && !strcmp(sx_trim(l), key)) {
            snprintf(out, n, "%s", sx_trim(eq + 1));
            found = 1;
        }
    }
    fclose(f);
    return found;
}

/* ---- colours ---- */
static int hexval(int c)
{
    return isdigit(c) ? c - '0' : tolower(c) >= 'a' && tolower(c) <= 'f' ? tolower(c) - 'a' + 10 : -1;
}

static int parse_hex(const char *s, Rgb *c)
{
    if (*s != '#')
        return 0;
    s++;
    size_t len = 0;
    while (hexval((unsigned char) s[len]) >= 0)
        len++;
    if (len == 3 || len == 4) {
        c->r = hexval(s[0]) / 15.0, c->g = hexval(s[1]) / 15.0, c->b = hexval(s[2]) / 15.0;
        return 1;
    }
    if (len == 6 || len == 8) {
        c->r = (hexval(s[0]) * 16 + hexval(s[1])) / 255.0;
        c->g = (hexval(s[2]) * 16 + hexval(s[3])) / 255.0;
        c->b = (hexval(s[4]) * 16 + hexval(s[5])) / 255.0;
        return 1;
    }
    return 0;
}

static double clamp1(double v)
{
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

/* GTK's shade(): lightness times k, in HLS (what gtk does, closely enough for a theme's colours) */
static Rgb shade(Rgb c, double k)
{
    double mx = c.r > c.g ? (c.r > c.b ? c.r : c.b) : (c.g > c.b ? c.g : c.b);
    double mn = c.r < c.g ? (c.r < c.b ? c.r : c.b) : (c.g < c.b ? c.g : c.b);
    double l = (mx + mn) / 2, s = 0, h = 0, d = mx - mn;
    if (d > 0) {
        s = l > 0.5 ? d / (2 - mx - mn) : d / (mx + mn);
        if (mx == c.r)
            h = (c.g - c.b) / d + (c.g < c.b ? 6 : 0);
        else if (mx == c.g)
            h = (c.b - c.r) / d + 2;
        else
            h = (c.r - c.g) / d + 4;
        h /= 6;
    }
    l = clamp1(l * k);
    s = clamp1(s * k);
    if (s == 0)
        return (Rgb) { l, l, l };
    double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
    double t[3] = { h + 1.0 / 3, h, h - 1.0 / 3 }, v[3];
    for (int i = 0; i < 3; i++) {
        double x = t[i] < 0 ? t[i] + 1 : t[i] > 1 ? t[i] - 1 : t[i];
        v[i] = x < 1.0 / 6 ? p + (q - p) * 6 * x : x < 0.5 ? q : x < 2.0 / 3 ? p + (q - p) * (2.0 / 3 - x) * 6 : p;
    }
    return (Rgb) { v[0], v[1], v[2] };
}

static Rgb mix(Rgb a, Rgb b, double t)
{
    return (Rgb) { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t };
}

static double lum(Rgb c)
{
    return 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b;
}

/* ---- a GTK theme's CSS: its @define-color lines, and an expression that uses them ---- */
typedef struct {
    char name[64];
    char value[160];
} Def;

typedef struct {
    Def d[400];
    int n;
} Defs;

static void defs_read(Defs *ds, const char *css)
{
    for (const char *p = css; (p = strstr(p, "@define-color")) && ds->n < 400;) {
        p += 13;
        while (isspace((unsigned char) *p))
            p++;
        Def *d = &ds->d[ds->n];
        size_t k = 0;
        while ((isalnum((unsigned char) *p) || *p == '_' || *p == '-') && k < sizeof d->name - 1)
            d->name[k++] = *p++;
        d->name[k] = 0;
        while (isspace((unsigned char) *p))
            p++;
        k = 0;
        while (*p && *p != ';' && k < sizeof d->value - 1)
            d->value[k++] = *p++;
        d->value[k] = 0;
        if (*d->name)
            ds->n++;
    }
}

static const char *defs_find(const Defs *ds, const char *name)
{
    for (int i = ds->n - 1; i >= 0; i--)        /* the last definition wins, as in CSS */
        if (!strcmp(ds->d[i].name, name))
            return ds->d[i].value;
    return NULL;
}

static int eval(const Defs *ds, const char **s, Rgb *out, int depth);

static void skip_ws(const char **s)
{
    while (isspace((unsigned char) **s))
        (*s)++;
}

static int eval_args(const Defs *ds, const char **s, Rgb *c1, Rgb *c2, double *num, int two_colors, int depth)
{
    skip_ws(s);
    if (**s != '(')
        return 0;
    (*s)++;
    if (!eval(ds, s, c1, depth + 1))
        return 0;
    skip_ws(s);
    if (**s != ',')
        return 0;
    (*s)++;
    if (two_colors) {
        if (!eval(ds, s, c2, depth + 1))
            return 0;
        skip_ws(s);
        if (**s != ',')
            return 0;
        (*s)++;
    }
    skip_ws(s);
    char *end;
    *num = strtod(*s, &end);
    if (end == *s)
        return 0;
    *s = end;
    skip_ws(s);
    if (**s != ')')
        return 0;
    (*s)++;
    return 1;
}

static int eval(const Defs *ds, const char **s, Rgb *out, int depth)
{
    if (depth > 12)
        return 0;
    skip_ws(s);
    const char *p = *s;
    if (*p == '#') {
        if (!parse_hex(p, out))
            return 0;
        p++;
        while (hexval((unsigned char) *p) >= 0)
            p++;
        *s = p;
        return 1;
    }
    if (*p == '@') {
        char name[64];
        size_t k = 0;
        p++;
        while ((isalnum((unsigned char) *p) || *p == '_' || *p == '-') && k < sizeof name - 1)
            name[k++] = *p++;
        name[k] = 0;
        *s = p;
        const char *v = defs_find(ds, name);
        return v && eval(ds, &v, out, depth + 1);
    }
    if (!strncmp(p, "rgba", 4) || !strncmp(p, "rgb", 3)) {
        p += p[3] == 'a' ? 4 : 3;
        skip_ws(&p);
        if (*p != '(')
            return 0;
        double v[3];
        p++;
        for (int i = 0; i < 3; i++) {
            char *end;
            v[i] = strtod(p, &end);
            if (end == p)
                return 0;
            p = end;
            if (*p == '%')
                v[i] *= 2.55, p++;
            skip_ws(&p);
            if (*p == ',')
                p++;
        }
        while (*p && *p != ')')
            p++;
        if (*p == ')')
            p++;
        *out = (Rgb) { clamp1(v[0] / 255), clamp1(v[1] / 255), clamp1(v[2] / 255) };
        *s = p;
        return 1;
    }
    Rgb a, b;
    double t;
    if (!strncmp(p, "shade", 5)) {
        p += 5;
        if (!eval_args(ds, &p, &a, NULL, &t, 0, depth))
            return 0;
        *out = shade(a, t);
        *s = p;
        return 1;
    }
    if (!strncmp(p, "mix", 3)) {
        p += 3;
        if (!eval_args(ds, &p, &a, &b, &t, 1, depth))
            return 0;
        *out = mix(a, b, t);
        *s = p;
        return 1;
    }
    if (!strncmp(p, "alpha", 5) || !strncmp(p, "lighter", 7) || !strncmp(p, "darker", 6)) {
        int light = p[0] == 'l', dark = p[0] == 'd';
        p += light ? 7 : dark ? 6 : 5;
        skip_ws(&p);
        if (*p != '(')
            return 0;
        p++;
        if (!eval(ds, &p, &a, depth + 1))
            return 0;
        while (*p && *p != ')')         /* alpha's number: the colour stays (no see-through here) */
            p++;
        if (*p == ')')
            p++;
        *out = light ? shade(a, 1.3) : dark ? shade(a, 0.7) : a;
        *s = p;
        return 1;
    }
    /* a few named colours themes use */
    static const struct { const char *name; Rgb c; } NAMED[] = {
        { "white", { 1, 1, 1 } }, { "black", { 0, 0, 0 } }, { "transparent", { 0, 0, 0 } },
    };
    for (size_t i = 0; i < sizeof NAMED / sizeof NAMED[0]; i++)
        if (!strncasecmp(p, NAMED[i].name, strlen(NAMED[i].name))) {
            *out = NAMED[i].c;
            *s = p + strlen(NAMED[i].name);
            return 1;
        }
    return 0;
}

static int color_of(const Defs *ds, const char *name, Rgb *out)
{
    const char *v = defs_find(ds, name);
    return v && eval(ds, &v, out, 0);
}

/* a theme's CSS with its own @import url("…") files before it (one level, local files only) */
static char *css_with_imports(const char *path)
{
    char *css = slurp(path, 1 << 20);
    if (!css)
        return NULL;
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash)
        *slash = 0;
    size_t total = strlen(css);
    char *all = strdup("");
    for (const char *p = css; (p = strstr(p, "@import"));) {
        p += 7;
        const char *q = strchr(p, '"');
        const char *semi = strchr(p, ';');
        if (!q || (semi && q > semi))
            continue;
        const char *e = strchr(q + 1, '"');
        if (!e)
            break;
        char name[512];
        snprintf(name, sizeof name, "%.*s", (int) (e - q - 1), q + 1);
        if (strncmp(name, "resource:", 9) && !strchr(name, ':')) {   /* resource:///… can't be read */
            char ip[1600];
            snprintf(ip, sizeof ip, "%s/%s", dir, name);
            char *inner = slurp(ip, 1 << 20);
            if (inner) {
                size_t il = strlen(inner), al = strlen(all);
                char *grown = realloc(all, al + il + 2);
                if (grown) {
                    all = grown;
                    memcpy(all + al, inner, il + 1);
                }
                free(inner);
            }
        }
        p = e;
    }
    size_t al = strlen(all);
    char *grown = realloc(all, al + total + 2);
    if (grown) {
        all = grown;
        memcpy(all + al, css, total + 1);
    }
    free(css);
    return all;
}

static char *theme_css(const char *name, int dark)
{
    const char *home = getenv("HOME");
    char dirs[4][1024];
    int nd = 0;
    if (home) {
        snprintf(dirs[nd++], sizeof dirs[0], "%s/.themes", home);
        snprintf(dirs[nd++], sizeof dirs[0], "%s/.local/share/themes", home);
    }
    snprintf(dirs[nd++], sizeof dirs[0], "/usr/local/share/themes");
    snprintf(dirs[nd++], sizeof dirs[0], "/usr/share/themes");
    for (int i = 0; i < nd; i++)
        for (int k = dark ? 0 : 1; k < 2; k++) {
            char p[1400];
            snprintf(p, sizeof p, "%s/%s/gtk-3.0/%s", dirs[i], name, k == 0 ? "gtk-dark.css" : "gtk.css");
            char *css = css_with_imports(p);
            if (css)
                return css;
        }
    return NULL;
}

/* ---- the result: a theme file's lines ---- */
static void hex(Rgb c, char out[8])
{
    snprintf(out, 8, "#%02x%02x%02x", (int) (clamp1(c.r) * 255 + 0.5), (int) (clamp1(c.g) * 255 + 0.5),
             (int) (clamp1(c.b) * 255 + 0.5));
}

/* "Noto Sans 10", "Cantarell Bold 11" → Xft's "Noto Sans:size=10" (the style words dropped) */
static void gtk_font_to_xft(const char *gtk, char *out, size_t n, int extra, int bold)
{
    char fam[200];
    snprintf(fam, sizeof fam, "%s", gtk);
    char *sp = strrchr(fam, ' ');
    double size = 0;
    if (sp && (size = atof(sp + 1)) > 0)
        *sp = 0;
    static const char *const STYLE[] = { " Regular", " Medium", " Bold", " Italic", " Oblique", " Light",
                                         " Semi-Bold", " Book" };
    for (size_t i = 0; i < sizeof STYLE / sizeof STYLE[0]; i++) {
        size_t fl = strlen(fam), sl = strlen(STYLE[i]);
        if (fl > sl && !strcasecmp(fam + fl - sl, STYLE[i]))
            fam[fl - sl] = 0;
    }
    if (size <= 0)
        size = 10;
    snprintf(out, n, "%s:size=%g%s", fam, size + extra, bold ? ":weight=bold" : "");
}

/* KDE's "Noto Sans,10,-1,5,50,0,0,0,0,0" → "Noto Sans 10" */
static int kde_font(const char *v, char *out, size_t n)
{
    const char *comma = strchr(v, ',');
    if (!comma)
        return 0;
    snprintf(out, n, "%.*s %d", (int) (comma - v), v, atoi(comma + 1));
    return 1;
}

static int kde_color(const char *v, Rgb *c)
{
    int r, g, b;
    if (sscanf(v, "%d,%d,%d", &r, &g, &b) != 3)
        return 0;
    *c = (Rgb) { r / 255.0, g / 255.0, b / 255.0 };
    return 1;
}

/* the desktop's look as a theme file's text into out; 1 when something of the desktop was found
 * (else Adwaita's colours, still a usable theme) */
int sx_desktop_theme(Display *dpy, int screen, char *out, size_t n)
{
    const char *home = getenv("HOME"), *session = getenv("XDG_CURRENT_DESKTOP");
    char ini[1024] = "", kde[1024] = "", name[200] = "", font[200] = "", v[200];
    if (home) {
        const char *xdg = getenv("XDG_CONFIG_HOME");
        snprintf(ini, sizeof ini, "%s/gtk-3.0/settings.ini", xdg && *xdg ? xdg : "");
        if (!(xdg && *xdg))
            snprintf(ini, sizeof ini, "%s/.config/gtk-3.0/settings.ini", home);
        snprintf(kde, sizeof kde, "%s/.config/kdeglobals", home);
    }
    int found = 0, dark = 0;
    if (!xsettings_string(dpy, screen, "Net/ThemeName", name, sizeof name))
        ini_get(ini, "Settings", "gtk-theme-name", name, sizeof name);
    if (!xsettings_string(dpy, screen, "Gtk/FontName", font, sizeof font))
        ini_get(ini, "Settings", "gtk-font-name", font, sizeof font);
    if (ini_get(ini, "Settings", "gtk-application-prefer-dark-theme", v, sizeof v))
        dark = !strcasecmp(v, "true") || !strcmp(v, "1");
    if (strcasestr(name, "dark"))
        dark = 1;
    Rgb bg = { 0.965, 0.961, 0.957 }, fg = { 0.180, 0.204, 0.212 }, sel = { 0.208, 0.518, 0.894 };   /* Adwaita */
    Rgb border, danger = { 0.878, 0.106, 0.141 }, ok = { 0.180, 0.761, 0.494 };
    int has_border = 0;
    if (dark)
        bg = (Rgb) { 0.208, 0.208, 0.208 }, fg = (Rgb) { 0.933, 0.933, 0.925 }, sel = (Rgb) { 0.082, 0.325, 0.620 };
    int in_kde = session && strcasestr(session, "KDE");
    if (in_kde) {                       /* Plasma: its own colours, also for GTK programs */
        Rgb c;
        if (ini_get(kde, "Colors:Window", "BackgroundNormal", v, sizeof v) && kde_color(v, &c))
            bg = c, found = 1;
        if (ini_get(kde, "Colors:Window", "ForegroundNormal", v, sizeof v) && kde_color(v, &c))
            fg = c, found = 1;
        if (ini_get(kde, "Colors:Selection", "BackgroundNormal", v, sizeof v) && kde_color(v, &c))
            sel = c, found = 1;
        if (!*font && ini_get(kde, "General", "font", v, sizeof v))
            kde_font(v, font, sizeof font);
    } else if (*name && strcasecmp(name, "Adwaita") && strcasecmp(name, "Adwaita-dark")) {
        char *css = theme_css(name, dark);
        if (css) {
            Defs *ds = calloc(1, sizeof *ds);
            if (ds) {
                defs_read(ds, css);
                Rgb c;
                if (color_of(ds, "theme_bg_color", &c) || color_of(ds, "bg_color", &c))
                    bg = c, found = 1;
                if (color_of(ds, "theme_fg_color", &c) || color_of(ds, "fg_color", &c))
                    fg = c, found = 1;
                if (color_of(ds, "theme_selected_bg_color", &c) || color_of(ds, "selected_bg_color", &c))
                    sel = c, found = 1;
                if (color_of(ds, "borders", &c) || color_of(ds, "border_color", &c))
                    border = c, has_border = 1;
                if (color_of(ds, "error_color", &c))
                    danger = c;
                if (color_of(ds, "success_color", &c))
                    ok = c;
                free(ds);
            }
            free(css);
        }
    } else if (*name) {
        found = 1;                      /* Adwaita: the colours above are its own */
    }
    int is_dark = lum(bg) < 0.5;
    Rgb surface = mix(bg, fg, 0.05), deep = mix(bg, is_dark ? (Rgb) { 0, 0, 0 } : fg, is_dark ? 0.25 : 0.08);
    if (!has_border)
        border = mix(bg, fg, 0.18);
    Rgb dim = mix(fg, bg, 0.40), off = mix(fg, bg, 0.62);
    char cb[8], cf[8], cs[8], cs2[8], cd[8], cbo[8], cdi[8], coff[8], cdan[8], cok[8];
    hex(bg, cb), hex(fg, cf), hex(sel, cs), hex(surface, cs2), hex(deep, cd), hex(border, cbo);
    hex(dim, cdi), hex(off, coff), hex(danger, cdan), hex(ok, cok);
    char fn[220] = "", fh[220] = "";
    if (*font) {
        gtk_font_to_xft(font, fn, sizeof fn, 0, 0);
        gtk_font_to_xft(font, fh, sizeof fh, 3, 1);
    }
    snprintf(out, n,
             "theme-name      = desktop\n"
             "theme-mode      = custom\n"
             "theme-tone      = %s\n"
             "theme-base      = %s\n"
             "desktop         = %s\n"
             "background      = %s\n"
             "surface         = %s\n"
             "background-dark = %s\n"
             "border          = %s\n"
             "foreground      = %s\n"
             "dim             = %s\n"
             "disabled        = %s\n"
             "accent          = %s\n"
             "focus           = %s\n"
             "danger          = %s\n"
             "ok              = %s\n"
             "radius          = 3\n"
             "%s%s%s"
             "%s%s%s",
             is_dark ? "dark" : "light", cs, cb, cb, cs2, cd, cbo, cf, cdi, coff, cs, cs, cdan, cok,
             *fn ? "font            = " : "", fn, *fn ? "\n" : "",
             *fh ? "font-heading    = " : "", fh, *fh ? "\n" : "");
    return found || *font;
}

/* ---- following the desktop live: its settings daemon rewrites _XSETTINGS_SETTINGS on its window
 * whenever the theme or the font changes (XFCE, MATE, Cinnamon, GNOME; Plasma passes its look on
 * to GTK the same way). We listen on that window; theme.c reads everything again then. ---- */
static Window XS_OWNER;

void sx_desktop_watch(Display *dpy, int screen)
{
    if (!dpy)
        return;
    char sel[32];
    snprintf(sel, sizeof sel, "_XSETTINGS_S%d", screen);
    Window owner = XGetSelectionOwner(dpy, XInternAtom(dpy, sel, False));
    if (owner == XS_OWNER)
        return;
    XS_OWNER = owner;
    if (owner != None) {
        int (*old)(Display *, XErrorEvent *) = XSetErrorHandler(NULL);
        XSelectInput(dpy, owner, PropertyChangeMask);   /* someone else's window: only its properties */
        XSync(dpy, False);
        XSetErrorHandler(old);
    }
}

int sx_desktop_event(Display *dpy, const XEvent *ev)
{
    static Atom prop;
    if (!prop)
        prop = XInternAtom(dpy, "_XSETTINGS_SETTINGS", False);
    return XS_OWNER != None && ev->type == PropertyNotify && ev->xproperty.window == XS_OWNER &&
           ev->xproperty.atom == prop;
}
