/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The theme: variables, like CSS custom properties, in ~/.config/slynx/theme.
 *
 *   # anything after # is a comment
 *   yellow     = #d4ff02          # your own name, used below
 *   accent     = $yellow          # $name = the value of another variable
 *   focus      = $accent
 *   radius     = 3
 *   font       = sans-serif:size=11
 *
 * The built-in defaults come first, then your file; whatever your file sets wins. Values are
 * resolved only at the end, so a variable may be used before the line that sets it. Unknown
 * names are simply kept for $references, so newer theme files work in older slynx versions. */
#include "slynx.h"
#include <errno.h>
#include <strings.h>
#include <fontconfig/fontconfig.h>
#include <X11/Xatom.h>
#include <time.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>

/* the neutral defaults: dark, quiet, sharp. A theme file makes it yours. */
static const char *DEFAULTS[][2] = {
    /* colours, by what they're for */
    { "background", "#1d1f24" },        /* the window */
    { "surface", "#26282e" },           /* things on it: fields, cards, buttons */
    { "background-dark", "#16181c" },   /* sidebars, the editor */
    /* automatic: the whole palette worked out from one colour (slynxsys → Appearance) */
    { "theme-mode", "custom" },         /* custom: every colour as set; auto: from theme-base */
    { "theme-tone", "dark" },           /* dark or light */
    { "theme-base", "#5c9cf5" },        /* the one colour */
    { "theme-harmony", "complementary" },/* monochromatic, analogous, complementary, split-complementary, triadic, tetradic */
    { "theme-tint", "none" },           /* the greys: none (pure grey), or 1, 2, 3: a hint of that colour */
    { "theme-depth", "70" },            /* how far the desktop gradient goes towards black / white, 0 … 100 */
    { "theme-name", "" },
    { "window-icons", "on" },                   /* a tiny icon left of each window's title */
    { "icon-theme", "auto" },                   /* auto: slynx's own; without them Breeze (Dark), Adwaita */
    { "icon-backup", "" },                      /* with slynx's own: where those it lacks come from (gtk: the GTK theme's) */
    { "icons-ours-only", "off" },               /* only slynx's own icons; letters where none yet */
    /* other toolkits: the GTK theme for GTK programs' shapes (empty: Adwaita, dark or light as the
     * window colour is); their colours come from this theme either way (apps/bridges/) */
    { "gtk-theme", "" },               /* what you call it (slynxsys keeps it in themes/ under this name) */
    { "desktop", "$background" },       /* the desktop behind all windows */
    { "desktop-mode", "color" },        /* color, or gradient: from desktop to desktop-to */
    { "desktop-to", "$sidebar" },       /* the gradient's other end */
    { "desktop-direction", "vertical" },/* vertical (top to bottom) or horizontal (left to right) */
    { "desktop-picture", "" },          /* a picture over it (PNG, JPEG, WebP), filling each screen; empty: none */
    { "desktop-picture-strength", "100" },  /* how strongly: 100 covers, less lets the colour through */
    { "foreground", "#e4e4e7" },        /* text */
    { "dim", "#8b8d96" },               /* quieter text */
    { "disabled", "#55575e" },
    { "accent", "#5c9cf5" },            /* selection, focus, the main button */
    { "accent-text", "auto" },          /* text on the accent: auto = dark or light, whichever reads */
    { "border", "#34363d" },
    { "focus", "$accent" },             /* the ring around what the keyboard is on */
    { "danger", "#e5534b" },            /* delete, shut down */
    { "ok", "#57ab5a" },
    /* type */
    { "font", "sans-serif:size=11" },
    { "font-heading", "sans-serif:size=14:weight=bold" },
    { "font-small", "auto" },
    { "font-fallback", "DejaVu Sans Mono" },    /* characters the fonts lack (✳, ⠋, arrows …) come from it */                   /* auto: the normal font, a bit smaller */
    { "font-mono", "monospace:size=11" },        /* the terminal's */
    /* how text is drawn, for every program (slynxsys hands it on as Xft.* resources) */
    { "font-antialias", "on" },                 /* smooth edges */
    { "font-hinting", "slight" },               /* none, slight, medium, full */
    { "font-subpixel", "none" },                /* none, rgb, bgr, vrgb, vbgr: the screen's pixel order */
    /* the terminal: black and white */
    { "terminal-background", "#000000" },
    { "terminal-foreground", "#ffffff" },
    { "terminal-opacity", "100" },              /* the background, 10 … 100 percent */
    /* shape and space, in pixels at scale 1 */
    { "radius", "3" },
    { "border-width", "1" },
    { "padding", "12" },
    { "spacing", "8" },
    /* how much hover and pressed change a colour, in percent */
    { "hover", "8" },
    { "pressed", "16" },
    /* the 3D look, "bevel": how strong in percent, 0 = flat. Not in here: a theme without it gets it
     * from the older bevel-style / bevel-strength (legacy_bevel), else 0 */
    /* the compositor's effects, off unless the theme switches them on (they cost a little) */
    { "shadows", "off" },               /* soft shadows under windows */
    { "fades", "off" },                 /* windows fade in and out */
    /* auto = the desktop's Xft.dpi / 96 (1 when it sets none), or a factor like 1.5 */
    { "scale", "auto" },
};

/* ---- the variables: a small list of name = value ---- */
#define MAX_VARS 128
static struct { char name[64], value[256]; } VARS[MAX_VARS];
static int N_VARS;

static void var_set(const char *name, const char *value)
{
    for (int i = 0; i < N_VARS; i++)
        if (!strcmp(VARS[i].name, name)) {
            snprintf(VARS[i].value, sizeof VARS[i].value, "%s", value);
            return;
        }
    if (N_VARS == MAX_VARS)
        return;
    snprintf(VARS[N_VARS].name, sizeof VARS[N_VARS].name, "%s", name);
    snprintf(VARS[N_VARS].value, sizeof VARS[N_VARS].value, "%s", value);
    N_VARS++;
}

/* the final value: $name is followed (a few steps deep, so a loop can't hang us) */
static const char *var_get(const char *name)
{
    for (int depth = 0; depth < 8; depth++) {
        const char *v = NULL;
        for (int i = 0; i < N_VARS && !v; i++)
            if (!strcmp(VARS[i].name, name))
                v = VARS[i].value;
        if (!v)
            return NULL;
        if (v[0] != '$')
            return v;
        name = v + 1;
    }
    fprintf(stderr, "slynx: theme: $%s goes round in circles\n", name);
    return NULL;
}

static char *theme_path(char *out, size_t n);

/* the theme a new user starts with: no theme file of your own yet, this one is read instead, and
 * the first Save writes it into yours with the change */
#define FIRST_THEME "mars"

static FILE *first_theme(void)
{
    char dir[1024], path[1100];
    sx_themes_system_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/" FIRST_THEME, dir);
    FILE *f = fopen(path, "r");
#ifdef SLYNX_SOURCE_THEMES
    if (!f)                             /* an older install without it: the source tree's */
        f = fopen(SLYNX_SOURCE_THEMES "/" FIRST_THEME, "r");
#endif
    return f;
}

#ifdef AICOVE_STANDALONE
/* AIcove, a program on any desktop: it always looks like that desktop. On slynx that's slynx's own
 * theme (the same toolkit: ~/.config/slynx/theme, read as it is); elsewhere its GTK theme's (or
 * KDE's) colours and font (desktop.c). There's no theme of its own to pick. */
static SxApp *LOADING;
int sx_desktop_theme(Display *dpy, int screen, char *out, size_t n);
void sx_desktop_watch(Display *dpy, int screen);

/* the window manager is slynx-wm: its check window is called "slynx" */
static int on_slynx(Display *dpy, int screen)
{
    if (!dpy)
        return 0;
    Atom check = XInternAtom(dpy, "_NET_SUPPORTING_WM_CHECK", False), name = XInternAtom(dpy, "_NET_WM_NAME", False);
    Atom type;
    int format;
    unsigned long n, after;
    unsigned char *data = NULL;
    Window w = None;
    if (XGetWindowProperty(dpy, RootWindow(dpy, screen), check, 0, 1, False, XA_WINDOW, &type, &format, &n, &after,
                           &data) == Success && data && n == 1)
        w = *(Window *) data;
    if (data)
        XFree(data);
    if (w == None)
        return 0;
    data = NULL;
    int yes = 0;
    int (*old)(Display *, XErrorEvent *) = XSetErrorHandler(NULL);
    if (XGetWindowProperty(dpy, w, name, 0, 16, False, AnyPropertyType, &type, &format, &n, &after, &data) == Success &&
        data && n == 5 && !memcmp(data, "slynx", 5))
        yes = 1;
    if (data)
        XFree(data);
    XSetErrorHandler(old);
    return yes;
}

/* slynx's theme: yours, else the one slynx starts with */
static FILE *slynx_theme(void)
{
    const char *c = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    char path[1024];
    if (c && *c == '/')
        snprintf(path, sizeof path, "%s/slynx/theme", c);
    else
        snprintf(path, sizeof path, "%s/.config/slynx/theme", home ? home : "");
    FILE *f = fopen(path, "r");
    if (!f)
        f = fopen("/usr/share/slynx/themes/mars", "r");
    if (!f)
        f = fopen("/usr/local/share/slynx/themes/mars", "r");
    return f;
}
#endif

static FILE *theme_file(void)
{
    char path[1024];
#ifdef AICOVE_STANDALONE
    (void) path;
    if (LOADING && on_slynx(LOADING->dpy, LOADING->screen)) {
        FILE *f = slynx_theme();
        if (f)
            return f;
    }
    static char text[4096];
    sx_desktop_theme(LOADING ? LOADING->dpy : NULL, LOADING ? LOADING->screen : 0, text, sizeof text);
    return fmemopen(text, strlen(text), "r");
#else
    FILE *f = fopen(theme_path(path, sizeof path), "r");
    return f || errno != ENOENT ? f : first_theme();
#endif
}

static void read_file(void)
{
    FILE *f = theme_file();
    if (!f)
        return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *l = sx_trim(line), *eq = strchr(l, '=');
        if (!*l || *l == '#' || !eq)
            continue;
        *eq = 0;
        char *value = sx_trim(eq + 1);
        /* a comment after the value starts at " #"; the value's own first "#" is a colour */
        for (char *p = value + 1; *p; p++)
            if (*p == '#' && isspace((unsigned char) p[-1])) {
                *p = 0;
                break;
            }
        var_set(sx_trim(l), sx_trim(value));
    }
    fclose(f);
}

/* ---- turning values into what widgets use ---- */
static void color(SxApp *app, XftColor *c, const char *name)
{
    const char *v = var_get(name);
    if (!v || !XftColorAllocName(app->dpy, app->visual, app->cmap, v, c)) {
        fprintf(stderr, "slynx: theme: %s = \"%s\" is not a colour, using grey\n", name, v ? v : "");
        XftColorAllocName(app->dpy, app->visual, app->cmap, "#808080", c);
    }
}

static int number(const char *name)
{
    const char *v = var_get(name);
    return v ? atoi(v) : 0;
}

/* themes from before the one slider: bevel-style flat (or none) = 0, soft or glow = bevel-strength */
static int legacy_bevel(void)
{
    const char *bs = var_get("bevel-style");
    return bs && (!strcmp(bs, "soft") || !strcmp(bs, "glow")) ? number("bevel-strength") : 0;
}

static void text(char *out, size_t n, const char *name)
{
    const char *v = var_get(name);
    snprintf(out, n, "%s", v ? v : "sans-serif");
}

/* perceived brightness, 0 … 1 */
static double luminance(const XftColor *c)
{
    return (0.299 * c->color.red + 0.587 * c->color.green + 0.114 * c->color.blue) / 65535.0;
}

/* what was changed with sx_theme_set since the file was read: what sx_theme_save writes */
static char CHANGED[MAX_VARS][64];
static int N_CHANGED;

/* font-small = auto: the normal font's family, about 85 % of its size (labels, hints) */
static void small_from(const char *normal, char *out, size_t n)
{
    snprintf(out, n, "sans-serif:size=9");
    FcPattern *p = FcNameParse((const FcChar8 *) normal);
    if (!p)
        return;
    FcChar8 *fam;
    double d;
    char family[260] = "sans-serif";
    if (FcPatternGetString(p, FC_FAMILY, 0, &fam) == FcResultMatch) {
        size_t k = 0;               /* characters that mean something in a name get a backslash */
        for (const char *s = (const char *) fam; *s && k + 2 < sizeof family; s++) {
            if (strchr("\\-:,", *s))
                family[k++] = '\\';
            family[k++] = *s;
        }
        family[k] = 0;
    }
    if (FcPatternGetDouble(p, FC_PIXEL_SIZE, 0, &d) == FcResultMatch)
        snprintf(out, n, "%s:pixelsize=%d", family, (int) (d * 0.85 + 0.5) < 8 ? 8 : (int) (d * 0.85 + 0.5));
    else if (FcPatternGetDouble(p, FC_SIZE, 0, &d) == FcResultMatch)
        snprintf(out, n, "%s:size=%d", family, (int) (d * 0.85 + 0.5) < 6 ? 6 : (int) (d * 0.85 + 0.5));
    else
        snprintf(out, n, "%s:size=9", family);
    FcPatternDestroy(p);
}

/* turn the variables into the theme struct */
static void apply(SxApp *app)
{
    SxTheme *t = &app->theme;
    color(app, &t->bg, "background");
    color(app, &t->surface, "surface");
    color(app, &t->sidebar, "background-dark");
    color(app, &t->fg, "foreground");
    color(app, &t->dim, "dim");
    color(app, &t->disabled, "disabled");
    color(app, &t->accent, "accent");
    color(app, &t->border, "border");
    color(app, &t->focus, "focus");
    color(app, &t->danger, "danger");
    color(app, &t->ok, "ok");
    const char *at = var_get("accent-text");
    if (!at || !strcmp(at, "auto")) {
        const char *pick = luminance(&t->accent) > 0.55 ? "#101014" : "#ffffff";
        XftColorAllocName(app->dpy, app->visual, app->cmap, pick, &t->accent_text);
    } else {
        color(app, &t->accent_text, "accent-text");
    }

    text(t->font, sizeof t->font, "font");
    text(t->font_heading, sizeof t->font_heading, "font-heading");
    text(t->font_small, sizeof t->font_small, "font-small");
    if (!strcmp(t->font_small, "auto"))
        small_from(t->font, t->font_small, sizeof t->font_small);

    t->radius = number("radius");
    t->border_width = number("border-width");
    t->padding = number("padding");
    t->spacing = number("spacing");
    /* touch mode (slynxsys → Appearance → Touch): roomier for fingers.
     * Rows and buttons are the font plus twice the spacing everywhere, so twice the spacing makes
     * a row about 48 px, the size fingers hit; the padding grows by half. Same theme otherwise. */
    if (sx_setting_bool("touch", "mode", 0)) {
        t->spacing *= 2;
        t->padding += t->padding / 2;
    }
    t->hover = number("hover");
    t->pressed = number("pressed");
    t->bevel = var_get("bevel") ? number("bevel") : legacy_bevel();
    if (t->bevel < 0)
        t->bevel = 0;
    if (t->bevel > 60)
        t->bevel = 60;
    const char *sc = var_get("scale");
    t->scale = sc && strcmp(sc, "auto") ? atof(sc) : 0;
}

void sx_theme_load(SxApp *app)
{
#ifdef AICOVE_STANDALONE
    LOADING = app;
    if (app && app->dpy)
        sx_desktop_watch(app->dpy, app->screen);     /* told when the desktop's theme changes */
#endif
    N_VARS = 0;
    N_CHANGED = 0;
    for (size_t i = 0; i < sizeof DEFAULTS / sizeof DEFAULTS[0]; i++)
        var_set(DEFAULTS[i][0], DEFAULTS[i][1]);
    read_file();
    if (!var_get("bevel")) {            /* an older theme: its 3D look as the one number */
        char v[16];
        snprintf(v, sizeof v, "%d", legacy_bevel());
        var_set("bevel", v);
    }
    apply(app);
}

void sx_app_apply_theme(SxApp *app);    /* app.c: scale, fonts, redraw everything */

/* change one variable now; every window follows at once. Saved only by sx_theme_save. */
/* a variable, not shown yet: for several at once (a palette), then sx_theme_apply_now once */
void sx_theme_put(const char *name, const char *value)
{
    var_set(name, value);
    int known = 0;
    for (int i = 0; i < N_CHANGED; i++)
        known |= !strcmp(CHANGED[i], name);
    if (!known && N_CHANGED < MAX_VARS)
        snprintf(CHANGED[N_CHANGED++], sizeof CHANGED[0], "%s", name);
}

void sx_theme_apply_now(SxApp *app)
{
    apply(app);
    sx_app_apply_theme(app);
}

void sx_theme_set(SxApp *app, const char *name, const char *value)
{
    sx_theme_put(name, value);
    sx_theme_apply_now(app);
}

void sx_theme_reload(SxApp *app)
{
    sx_theme_load(app);
    sx_app_apply_theme(app);
}

/* every folder of dir that isn't there yet (mkdir -p); 0 when it's there now */
int sx_mkdirs(const char *dir, int mode)
{
    char p[4096];
    snprintf(p, sizeof p, "%s", dir);
    for (char *s = p + 1; *s; s++)
        if (*s == '/') {
            *s = 0;
            mkdir(p, (mode_t) mode);
            *s = '/';
        }
    return mkdir(p, (mode_t) mode) == 0 || errno == EEXIST ? 0 : -1;
}

/* the folders a file will be in */
int sx_mkdirs_for(const char *file, int mode)
{
    char d[4096];
    snprintf(d, sizeof d, "%s", file);
    char *slash = strrchr(d, '/');
    if (!slash || slash == d)
        return 0;
    *slash = 0;
    return sx_mkdirs(d, mode);
}

/* a theme variable as on/off: on, yes, true, 1 are on; off, no, false, 0 are off; anything else
 * (or none) is dflt. The one place that says what "on" is, for every program */
int sx_theme_bool(const char *name, int dflt)
{
    const char *v = sx_theme_get(name);
    if (!v)
        return dflt;
    if (!strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true") || !strcmp(v, "1"))
        return 1;
    if (!strcasecmp(v, "off") || !strcasecmp(v, "no") || !strcasecmp(v, "false") || !strcmp(v, "0"))
        return 0;
    return dflt;
}

/* a file in your config folder: $XDG_CONFIG_HOME, else ~/.config (every slynx program asks here,
 * so none puts a file somewhere else): sx_config_path("slynx/bar", …) */
void sx_config_path(const char *rel, char *out, size_t n)
{
    const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
#ifdef AICOVE_STANDALONE
    /* AIcove keeps its own in ~/.config/aicove, never in slynx's folder; shared files
     * (mimeapps.list …) stay where every program reads them */
    char mapped[1024];
    if (!strncmp(rel, "slynx/", 6) || !strcmp(rel, "slynx")) {
        snprintf(mapped, sizeof mapped, "aicove%s", rel + 5);
        rel = mapped;
    }
#endif
    if (xdg && *xdg)
        snprintf(out, n, "%s/%s", xdg, rel);
    else
        snprintf(out, n, "%s/.config/%s", home && *home ? home : "/tmp", rel);
}

static char *theme_path(char *out, size_t n)
{
    sx_config_path("slynx/theme", out, n);
    return out;
}

/* Write the changed variables into the theme file: a line that sets one is replaced in place
 * (its comment kept), the others are added at the end. Everything else in the file stays as you
 * wrote it. */
int sx_theme_save(SxApp *app)
{
    (void) app;
    char path[1024], tmp[1100];
    theme_path(path, sizeof path);
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = 0;
        mkdir(dir, 0755);           /* ~/.config/slynx, if it isn't there yet */
    }
    int done[MAX_VARS] = { 0 };
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *out = fopen(tmp, "w");
    if (!out)
        return 0;
    /* yours; none yet: the first theme's lines (not its comments), and from now on it's yours */
    FILE *in = fopen(path, "r");
    int from_first = 0;
    if (!in && errno == ENOENT && (in = first_theme())) {
        from_first = 1;
        fprintf(out, "# your theme; it started as " FIRST_THEME ", the one slynx comes with\n");
    }
    char line[512];
    while (in && fgets(line, sizeof line, in)) {
        char probe[512];
        snprintf(probe, sizeof probe, "%s", line);
        if (from_first && *sx_trim(probe) == '#')
            continue;
        char copy[512], *l, *eq;
        snprintf(copy, sizeof copy, "%s", line);
        l = sx_trim(copy);
        eq = strchr(l, '=');
        int replaced = 0;
        if (*l && *l != '#' && eq) {
            *eq = 0;
            char *name = sx_trim(l);
            for (int i = 0; i < N_CHANGED; i++)
                if (!strcmp(CHANGED[i], name)) {
                    /* keep a comment at the end of the line */
                    char *value = sx_trim(eq + 1), *comment = NULL;
                    for (char *p = value + 1; *p; p++)
                        if (*p == '#' && isspace((unsigned char) p[-1])) {
                            comment = p;
                            break;
                        }
                    const char *v = NULL;
                    for (int k = 0; k < N_VARS; k++)
                        if (!strcmp(VARS[k].name, name))
                            v = VARS[k].value;
                    fprintf(out, "%-11s = %s%s%s\n", name, v ? v : "", comment ? "   " : "", comment ? comment : "");
                    done[i] = replaced = 1;
                    break;
                }
        }
        if (!replaced)
            fputs(line, out);
    }
    if (in)
        fclose(in);
    for (int i = 0; i < N_CHANGED; i++)
        if (!done[i]) {
            const char *v = NULL;
            for (int k = 0; k < N_VARS; k++)
                if (!strcmp(VARS[k].name, CHANGED[i]))
                    v = VARS[k].value;
            fprintf(out, "%-11s = %s\n", CHANGED[i], v ? v : "");
        }
    int ok = fclose(out) == 0 && rename(tmp, path) == 0;
    if (ok) {
        N_CHANGED = 0;
        sx_theme_announce(app);
    }
    return ok;
}

/* ---- a saved theme, for every slynx program at once ----
 * The one who saved sets _SLYNX_THEME on the root window (a number that goes up); every slynx
 * program watches the root window and reads the theme file again when it changes. Plain X11:
 * no files to watch, works on every system X runs on. */
Atom sx_theme_atom(SxApp *app)
{
    static Atom a;
    if (!a)
        a = XInternAtom(app->dpy, "_SLYNX_THEME", False);
    return a;
}

void sx_theme_announce(SxApp *app)
{
    static long n;
    long v = (long) time(NULL) * 1000 + (++n % 1000);
    XChangeProperty(app->dpy, app->root, sx_theme_atom(app), XA_CARDINAL, 32, PropModeReplace, (unsigned char *) &v, 1);
    XFlush(app->dpy);
}

int sx_theme_event(SxApp *app, const XEvent *ev)
{
    return ev->type == PropertyNotify && ev->xproperty.window == app->root &&
           ev->xproperty.atom == sx_theme_atom(app) && ev->xproperty.state == PropertyNewValue;
}

/* a colour moved toward another by pct percent: how hover and pressed are made */
void sx_color_mix(SxApp *app, const XftColor *a, const XftColor *b, int pct, XftColor *out)
{
    XRenderColor c = {
        .red = (unsigned short) (a->color.red + (b->color.red - a->color.red) * pct / 100),
        .green = (unsigned short) (a->color.green + (b->color.green - a->color.green) * pct / 100),
        .blue = (unsigned short) (a->color.blue + (b->color.blue - a->color.blue) * pct / 100),
        .alpha = 0xffff,
    };
    XftColorAllocValue(app->dpy, app->visual, app->cmap, &c, out);
}

/* the value of any variable, also your own ones; NULL if there's no such name */
const char *sx_theme_get(const char *name)
{
    return var_get(name);
}

/* what the file (or the defaults) says, before following $names: "$yellow", "#813d9c" */
const char *sx_theme_get_raw(const char *name)
{
    for (int i = 0; i < N_VARS; i++)
        if (!strcmp(VARS[i].name, name))
            return VARS[i].value;
    return NULL;
}

/* ---- theme files besides the one in use: saved themes ----
 * ~/.config/slynx/themes/<name>, the same format as the theme file. Read one to show it (a
 * preview), or make it the one in use. */
#define FILE_VARS 160
struct SxThemeFile {
    char name[FILE_VARS][64], value[FILE_VARS][256];
    int n;
    char resolved[256];
};

SxThemeFile *sx_theme_file_load(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return NULL;
    SxThemeFile *tf = calloc(1, sizeof *tf);
    char line[512];
    while (fgets(line, sizeof line, f) && tf->n < FILE_VARS) {
        char *l = sx_trim(line), *eq = strchr(l, '=');
        if (!*l || *l == '#' || !eq)
            continue;
        *eq = 0;
        char *value = sx_trim(eq + 1);
        for (char *p = value + 1; *p; p++)
            if (*p == '#' && isspace((unsigned char) p[-1])) {
                *p = 0;
                break;
            }
        snprintf(tf->name[tf->n], sizeof tf->name[0], "%s", !strcmp(sx_trim(l), "sidebar") ? "background-dark" : sx_trim(l));   /* the old name */
        snprintf(tf->value[tf->n], sizeof tf->value[0], "%s", sx_trim(value));
        tf->n++;
    }
    fclose(f);
    return tf;
}

/* a variable's final value: the file's, following $names, else the default */
const char *sx_theme_file_get(SxThemeFile *tf, const char *name)
{
    for (int depth = 0; depth < 8; depth++) {
        const char *v = NULL;
        for (int i = tf->n - 1; i >= 0 && !v; i--)          /* the last line that sets it */
            if (!strcmp(tf->name[i], name))
                v = tf->value[i];
        for (size_t i = 0; i < sizeof DEFAULTS / sizeof DEFAULTS[0] && !v; i++)
            if (!strcmp(DEFAULTS[i][0], name))
                v = DEFAULTS[i][1];
        if (!v)
            return NULL;
        if (v[0] != '$') {
            snprintf(tf->resolved, sizeof tf->resolved, "%s", v);
            return tf->resolved;
        }
        name = v + 1;
    }
    return NULL;
}

void sx_theme_file_free(SxThemeFile *tf)
{
    free(tf);
}

/* the themes that come with slynx (installed with it); not installed (tried from the build
 * folder, README "Try it without installing"): the ones in the source tree it was built from */
void sx_themes_system_dir(char *out, size_t n)
{
#ifdef SLYNX_DATADIR
    snprintf(out, n, "%s/themes", SLYNX_DATADIR);
#else
    snprintf(out, n, "/usr/local/share/slynx/themes");
#endif
#ifdef SLYNX_SOURCE_THEMES
    struct stat st;
    if (stat(out, &st) != 0 || !S_ISDIR(st.st_mode))
        snprintf(out, n, "%s", SLYNX_SOURCE_THEMES);
#endif
}

void sx_themes_dir(char *out, size_t n)
{
    sx_config_path("slynx/themes", out, n);
}

static int copy_file(const char *from, const char *to)
{
    FILE *in = fopen(from, "r");
    if (!in)
        return 0;
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.new", to);
    FILE *out = fopen(tmp, "w");
    if (!out) {
        fclose(in);
        return 0;
    }
    char buf[4096];
    size_t got;
    while ((got = fread(buf, 1, sizeof buf, in)) > 0)
        fwrite(buf, 1, got, out);
    fclose(in);
    return fclose(out) == 0 && rename(tmp, to) == 0;
}

/* the theme in use, kept under a name (written as it is in the file: save first) */
int sx_theme_save_as(const char *name)
{
    char dir[1024], path[1200], cur[1024];
    sx_themes_dir(dir, sizeof dir);
    char parent[1024];
    snprintf(parent, sizeof parent, "%s", dir);
    char *slash = strrchr(parent, '/');
    if (slash) {
        *slash = 0;
        mkdir(parent, 0755);
    }
    mkdir(dir, 0755);
    snprintf(path, sizeof path, "%s/%s", dir, name);
    return copy_file(theme_path(cur, sizeof cur), path);
}

/* a saved theme becomes the one in use; every slynx program follows at once */
/* the fonts are the same in every theme: the Fonts tab writes them into all of yours
 * (sx_themes_fonts_everywhere), and a theme that came with slynx takes them over when it's used */
static const char *const PERSONAL[] = {
    "font", "font-heading", "font-small", "font-fallback", "font-mono",
    "font-antialias", "font-hinting", "font-subpixel",
};
#define N_PERSONAL (sizeof PERSONAL / sizeof PERSONAL[0])

/* one saved theme: its PERSONAL lines replaced by the values now (comments at the ends kept);
 * those it lacks added at the end */
static int fonts_into(const char *path)
{
    char tmp[1200], line[512];
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *in = fopen(path, "r"), *out = in ? fopen(tmp, "w") : NULL;
    if (!out) {
        if (in)
            fclose(in);
        return 0;
    }
    int done[N_PERSONAL] = { 0 };
    while (fgets(line, sizeof line, in)) {
        char copy[512], *l, *eq;
        snprintf(copy, sizeof copy, "%s", line);
        l = sx_trim(copy);
        eq = strchr(l, '=');
        int replaced = 0;
        if (*l && *l != '#' && eq) {
            *eq = 0;
            char *name = sx_trim(l);
            for (size_t i = 0; i < N_PERSONAL; i++) {
                const char *v = var_get(PERSONAL[i]);
                if (!strcmp(name, PERSONAL[i]) && v) {
                    char *value = sx_trim(eq + 1), *comment = NULL;
                    for (char *q = value + 1; *q; q++)
                        if (*q == '#' && isspace((unsigned char) q[-1])) {
                            comment = q;
                            break;
                        }
                    fprintf(out, "%-11s = %s%s%s\n", name, v, comment ? "   " : "", comment ? comment : "");
                    done[i] = replaced = 1;
                }
            }
        }
        if (!replaced)
            fputs(line, out);
    }
    for (size_t i = 0; i < N_PERSONAL; i++) {
        const char *v = var_get(PERSONAL[i]);
        if (!done[i] && v)
            fprintf(out, "%-11s = %s\n", PERSONAL[i], v);
    }
    fclose(in);
    if (fclose(out) != 0 || rename(tmp, path) != 0) {
        unlink(tmp);
        return 0;
    }
    return 1;
}

int sx_themes_fonts_everywhere(void)
{
    char dir[1024];
    sx_themes_dir(dir, sizeof dir);
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    int failed = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || strstr(e->d_name, ".new"))
            continue;
        char p[1400];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(p, &st) == 0 && S_ISREG(st.st_mode) && !fonts_into(p))
            failed++;
    }
    closedir(d);
    return failed;
}

int sx_theme_use_file(SxApp *app, const char *path)
{
    char cur[1024], keep[N_PERSONAL][256];
    int had[N_PERSONAL];
    for (size_t i = 0; i < N_PERSONAL; i++) {     /* as the file has them now */
        const char *v = sx_theme_get(PERSONAL[i]);
        had[i] = v != NULL;
        snprintf(keep[i], sizeof keep[i], "%s", v ? v : "");
    }
    if (!copy_file(path, theme_path(cur, sizeof cur)))
        return 0;
    sx_theme_reload(app);
    for (size_t i = 0; i < N_PERSONAL; i++) {
        const char *v = sx_theme_get(PERSONAL[i]);
        if (had[i] && (!v || strcmp(v, keep[i])))
            sx_theme_set(app, PERSONAL[i], keep[i]);
    }
    if (N_CHANGED)
        sx_theme_save(app);             /* written into the theme file (and announced) */
    else
        sx_theme_announce(app);
    return 1;
}
