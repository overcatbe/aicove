/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Icons by name, from the icon theme, the freedesktop.org way (Icon Theme Specification).
 *
 * A theme is a folder under ~/.icons, ~/.local/share/icons or <XDG_DATA_DIRS>/icons with an
 * index.theme: its Directories (16x16/apps, scalable/apps …), each with a Size and a Type (Fixed,
 * Scalable with MinSize/MaxSize, or Threshold), and the themes it Inherits. We look for name.svg
 * and name.png in the theme, then in what it inherits, then in hicolor (where programs put their
 * own icons), then in /usr/share/pixmaps; in each theme the directory nearest the size wins, and
 * at the same distance SVG beats PNG (it is sharp at any size).
 *
 * Which theme: the theme variable icon-theme; "auto" takes slynx's own (share/icons/slynx), and
 * only where that isn't installed Breeze Dark for a dark slynx theme, Breeze for a light one, else
 * Adwaita, else hicolor.
 *
 * icons-ours-only = on: only slynx's own theme (share/icons/slynx), nothing else, never a
 * program's own file; where there is none, sx_icon_letter gives the program's first letter
 * (letters/a.svg …), and where that isn't drawn yet either, the caller writes the letter.
 *
 * SVG icons take the theme's colours through a style sheet of ours (theme_css): KDE's classes
 * (ColorScheme-Text, -Highlight …, which Breeze's small icons use with fill:currentColor) and our
 * own: slynx-1, slynx-2, slynx-3 (the three harmony colours), slynx-fg, slynx-bg, slynx-accent,
 * slynx-danger, slynx-ok. An icon says class="slynx-1" and fill (or stroke) "currentColor".
 *
 * SVG is drawn by slynx's SVG reader (svg/, grown from nanosvg) at exactly the size asked; PNG is read by
 * libpng (the system's, so it gets its security fixes there). Either way an SxImage comes back. */
#include "slynx.h"
#include <sys/stat.h>
#include <ctype.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#include "svg/svg.h"
#include "svg/svgrast.h"
#pragma GCC diagnostic pop

#define MAX_BASES 8
#define MAX_CHAIN 8

static char BASES[MAX_BASES][512];
static int N_BASES = -1;

static void bases(void)
{
    if (N_BASES >= 0)
        return;
    N_BASES = 0;
    const char *home = getenv("HOME"), *dh = getenv("XDG_DATA_HOME"), *dd = getenv("XDG_DATA_DIRS");
#if defined(AICOVE_STANDALONE) && defined(SLYNX_DATADIR)
    snprintf(BASES[N_BASES++], sizeof BASES[0], "%s/icons", SLYNX_DATADIR);    /* AIcove's own copy first */
    snprintf(BASES[N_BASES++], sizeof BASES[0], "%s/data/icons", AICOVE_SOURCE);  /* not installed: the source's */
#endif
    if (home)
        snprintf(BASES[N_BASES++], sizeof BASES[0], "%s/.icons", home);
    if (dh && *dh)
        snprintf(BASES[N_BASES++], sizeof BASES[0], "%s/icons", dh);
    else if (home)
        snprintf(BASES[N_BASES++], sizeof BASES[0], "%s/.local/share/icons", home);
    char dirs[2048];
    snprintf(dirs, sizeof dirs, "%s", dd && *dd ? dd : "/usr/local/share:/usr/share");
    for (char *save, *p = strtok_r(dirs, ":", &save); p && N_BASES < MAX_BASES; p = strtok_r(NULL, ":", &save))
        snprintf(BASES[N_BASES++], sizeof BASES[0], "%s/icons", p);
}

/* the theme's index.theme, in the first place that has one */
static FILE *index_of(const char *theme)
{
    bases();
    for (int i = 0; i < N_BASES; i++) {
        char p[1100];
        snprintf(p, sizeof p, "%s/%s/index.theme", BASES[i], theme);
        FILE *f = fopen(p, "r");
        if (f)
            return f;
    }
    return NULL;
}

int sx_icon_theme_exists(const char *theme)
{
    FILE *f = index_of(theme);
    if (f)
        fclose(f);
    return f != NULL;
}

/* the icons that go with the GTK theme (gtk-theme): the ones its index.theme names (IconTheme=),
 * else an icon theme of the same name (Breeze → breeze), else Breeze or Adwaita as light or dark */
const char *sx_gtk_icon_theme(SxApp *app)
{
    static char name[128];
    const char *gt = sx_theme_get("gtk-theme"), *home = getenv("HOME");
    char g[128];
    snprintf(g, sizeof g, "%s", gt && *gt ? gt : "Adwaita");
    char dirs[3][1024];
    snprintf(dirs[0], sizeof dirs[0], "%s/.themes", home ? home : "");
    snprintf(dirs[1], sizeof dirs[1], "%s/.local/share/themes", home ? home : "");
    snprintf(dirs[2], sizeof dirs[2], "/usr/share/themes");
    for (int k = 0; k < 3; k++) {
        char p[1300], line[512];
        snprintf(p, sizeof p, "%s/%s/index.theme", dirs[k], g);
        FILE *f = fopen(p, "r");
        while (f && fgets(line, sizeof line, f))
            if (!strncmp(line, "IconTheme=", 10)) {
                line[strcspn(line, "\r\n")] = 0;
                if (sx_icon_theme_exists(line + 10)) {
                    snprintf(name, sizeof name, "%s", line + 10);
                    fclose(f);
                    return name;
                }
            }
        if (f)
            fclose(f);
    }
    char low[128];
    snprintf(low, sizeof low, "%s", g);
    for (char *p = low; *p; p++)
        *p = (char) tolower((unsigned char) *p);
    const char *same[] = { g, low };
    for (int i = 0; i < 2; i++)
        if (sx_icon_theme_exists(same[i])) {
            snprintf(name, sizeof name, "%s", same[i]);
            return name;
        }
    const XRenderColor *bg = &app->theme.bg.color;
    int dark = (bg->red * 299 + bg->green * 587 + bg->blue * 114) / 1000 < 0x8000;
    const char *tries[] = { dark ? "breeze-dark" : "breeze", "Adwaita", "hicolor" };
    for (int i = 0; i < 3; i++)
        if (sx_icon_theme_exists(tries[i])) {
            snprintf(name, sizeof name, "%s", tries[i]);
            return name;
        }
    return "hicolor";
}

const char *sx_icon_theme(SxApp *app)
{
    static char name[128];
    const char *v = sx_theme_get("icon-theme");
    if (v && !strcmp(v, "gtk"))             /* the GTK theme's own icons */
        return sx_gtk_icon_theme(app);
    if (v && *v && strcmp(v, "auto") && sx_icon_theme_exists(v)) {
        snprintf(name, sizeof name, "%s", v);
        return name;
    }
    /* auto: ours; without them, by how light the window colour is */
    if (sx_icon_theme_exists("slynx")) {
        snprintf(name, sizeof name, "slynx");
        return name;
    }
    const XRenderColor *bg = &app->theme.bg.color;
    int dark = (bg->red * 299 + bg->green * 587 + bg->blue * 114) / 1000 < 0x8000;
    const char *tries[] = { dark ? "breeze-dark" : "breeze", "Adwaita", "hicolor" };
    for (int i = 0; i < 3; i++)
        if (sx_icon_theme_exists(tries[i])) {
            snprintf(name, sizeof name, "%s", tries[i]);
            return name;
        }
    return "hicolor";
}

/* one directory of a theme, as index.theme describes it */
typedef struct {
    char dir[256];
    int size, min, max, threshold, scale;
    char type;                          /* F fixed, S scalable, T threshold */
} Dir;

static int distance(const Dir *d, int size)
{
    if (d->type == 'F')
        return abs(d->size - size);
    if (d->type == 'S')
        return size < d->min ? d->min - size : size > d->max ? size - d->max : 0;
    return size < d->size - d->threshold ? d->size - d->threshold - size
         : size > d->size + d->threshold ? size - d->size - d->threshold : 0;
}

/* look in one theme; *inherits gets its Inherits= line. 1 if found (path in out, distance in *best) */
static int in_theme(const char *theme, const char *name, int size, char *out, size_t n, char *inherits, size_t in_n)
{
    FILE *f = index_of(theme);
    *inherits = 0;
    if (!f)
        return 0;
    char line[8192], group[256] = "";  /* a group is a directory: same size as Dir.dir */
    Dir cur = { 0 };
    int have = 0, best = 1 << 30, best_svg = 0;
    /* each [group] that is a directory: when the next one starts, try the one before */
#define TRY_DIR()                                                                                              \
    do {                                                                                                       \
        if (have && cur.scale <= 1) {                                                                         \
            int dist = distance(&cur, size);                                                                  \
            for (int b = 0; b < N_BASES && dist <= best; b++)                                                 \
                for (int svg = 1; svg >= 0; svg--) {                                                          \
                    char p[1600];                                                                              \
                    snprintf(p, sizeof p, "%s/%s/%s/%s.%s", BASES[b], theme, cur.dir, name, svg ? "svg" : "png"); \
                    if ((dist < best || (svg && !best_svg)) && access(p, R_OK) == 0) {                         \
                        best = dist, best_svg = svg;                                                           \
                        snprintf(out, n, "%s", p);                                                             \
                    }                                                                                          \
                }                                                                                              \
        }                                                                                                      \
        have = 0;                                                                                              \
    } while (0)
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '[') {
            TRY_DIR();
            char *e = strchr(line, ']');
            snprintf(group, sizeof group, "%.*s", e ? (int) (e - line - 1) : 0, line + 1);
            if (strcmp(group, "Icon Theme")) {
                memset(&cur, 0, sizeof cur);
                memcpy(cur.dir, group, sizeof cur.dir);
                cur.threshold = 2, cur.type = 'T', cur.scale = 1;
                have = 1;
            }
            continue;
        }
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = 0;
        const char *k = line, *v = eq + 1;
        if (!strcmp(group, "Icon Theme")) {
            if (!strcmp(k, "Inherits"))
                snprintf(inherits, in_n, "%s", v);
        } else if (have) {
            if (!strcmp(k, "Size"))
                cur.size = atoi(v);
            else if (!strcmp(k, "MinSize"))
                cur.min = atoi(v);
            else if (!strcmp(k, "MaxSize"))
                cur.max = atoi(v);
            else if (!strcmp(k, "Threshold"))
                cur.threshold = atoi(v);
            else if (!strcmp(k, "Scale"))
                cur.scale = atoi(v);
            else if (!strcmp(k, "Type"))
                cur.type = !strcasecmp(v, "Fixed") ? 'F' : !strcasecmp(v, "Scalable") ? 'S' : 'T';
        }
    }
    TRY_DIR();
#undef TRY_DIR
    fclose(f);
    return best < (1 << 30);
}

int sx_icons_ours_only(void)
{
    const char *v = sx_theme_get("icons-ours-only");
    return v && (!strcmp(v, "on") || !strcmp(v, "yes") || !strcmp(v, "true") || !strcmp(v, "1"));
}

/* only from slynx's own theme (whatever icon-theme says), NULL if we haven't drawn it: for the tray
 * and the title bars, which ask us first and the program's own picture only after */
/* slynx's own icon by a program's name: as it is asked for first (net.lutris.Lutris, xpdfIcon keep
 * their capitals, so do our files), then in small letters */
static int ours(const char *name, int size, char *path, size_t n)
{
    char inherits[512], low[256];
    bases();
    if (in_theme("slynx", name, size, path, n, inherits, sizeof inherits))
        return 1;
    snprintf(low, sizeof low, "%s", name);
    for (char *p = low; *p; p++)
        *p = (char) tolower((unsigned char) *p);
    return strcmp(low, name) && in_theme("slynx", low, size, path, n, inherits, sizeof inherits);
}

SxImage *sx_icon_load_ours(SxApp *app, const char *name, int size)
{
    if (!name || !*name || name[0] == '/')
        return NULL;
    char path[1600];
    if (!ours(name, size, path, sizeof path))
        return NULL;
    return sx_image_load(app, path, size);
}

int sx_icon_path(SxApp *app, const char *name, int size, char *out, size_t n)
{
    if (!name || !*name)
        return 0;
    if (sx_icons_ours_only()) {                 /* slynx's own theme, and nothing else */
        char base[256];
        if (name[0] == '/') {                   /* a file (Icon=/…/aicove.svg): ours by its name */
            const char *b = strrchr(name, '/') + 1;
            snprintf(base, sizeof base, "%s", b);
            char *dot = strrchr(base, '.');
            if (dot && (!strcmp(dot, ".svg") || !strcmp(dot, ".png") || !strcmp(dot, ".xpm")))
                *dot = 0;
            name = base;
        }
        return *name && ours(name, size, out, n);
    }
    if (name[0] == '/') {                       /* a file already */
        snprintf(out, n, "%s", name);
        return access(out, R_OK) == 0;
    }
    bases();
    /* the theme, what it inherits (breadth first), hicolor last */
    char chain[MAX_CHAIN][128];
    int nc = 0, done = 0;
    snprintf(chain[nc++], sizeof chain[0], "%s", sx_icon_theme(app));
    const char *backup = sx_theme_get("icon-backup");   /* slynx's own first, those it lacks from this */
    if (backup && !strcmp(backup, "gtk"))               /* the GTK theme's icons */
        backup = sx_gtk_icon_theme(app);
    if (!strcmp(chain[0], "slynx") && backup && *backup && strcmp(backup, "slynx") && sx_icon_theme_exists(backup))
        snprintf(chain[nc++], sizeof chain[0], "%s", backup);
    while (done < nc) {
        char inherits[512];
        if (in_theme(chain[done], name, size, out, n, inherits, sizeof inherits))
            return 1;
        for (char *save, *p = strtok_r(inherits, ",", &save); p && nc < MAX_CHAIN; p = strtok_r(NULL, ",", &save)) {
            int seen = 0;
            for (int i = 0; i < nc; i++)
                seen |= !strcmp(chain[i], p);
            if (!seen && strcmp(p, "hicolor"))
                snprintf(chain[nc++], sizeof chain[0], "%s", p);
        }
        done++;
    }
    char inherits[512];
    if (in_theme("hicolor", name, size, out, n, inherits, sizeof inherits))
        return 1;
    const char *ext[] = { "svg", "png", "xpm" };
    for (int i = 0; i < 2; i++) {
        snprintf(out, n, "/usr/share/pixmaps/%s.%s", name, ext[i]);
        if (access(out, R_OK) == 0)
            return 1;
    }
    return 0;
}

/* RGBA bytes (not premultiplied) → 0xAARRGGBB */
static void hex(const XftColor *c, char *out)
{
    snprintf(out, 8, "#%02x%02x%02x", c->color.red >> 8, c->color.green >> 8, c->color.blue >> 8);
}

/* the theme as a style sheet for icons: every class sets "color", which currentColor takes */
static const char *theme_css(SxApp *app)
{
    static char css[2048];
    SxTheme *t = &app->theme;
    char fg[8], bg[8], sf[8], ac[8], at[8], dg[8], ok[8], fc[8], h[3][8];
    hex(&t->fg, fg), hex(&t->bg, bg), hex(&t->surface, sf), hex(&t->accent, ac), hex(&t->accent_text, at);
    hex(&t->danger, dg), hex(&t->ok, ok), hex(&t->focus, fc);
    sx_theme_harmony(h);
    snprintf(css, sizeof css,
             ".ColorScheme-Text, .ColorScheme-ViewText, .ColorScheme-ButtonText, .slynx-fg { color: %s }\n"
             ".ColorScheme-Background, .slynx-bg { color: %s }\n"
             ".ColorScheme-ViewBackground, .ColorScheme-ButtonBackground { color: %s }\n"
             ".ColorScheme-Highlight, .ColorScheme-ButtonFocus, .slynx-accent { color: %s }\n"
             ".ColorScheme-HighlightedText { color: %s }\n"
             ".ColorScheme-NegativeText, .slynx-danger { color: %s }\n"
             ".ColorScheme-PositiveText, .slynx-ok { color: %s }\n"
             ".ColorScheme-NeutralText { color: %s }\n"
             ".slynx-1 { color: %s }\n.slynx-2 { color: %s }\n.slynx-3 { color: %s }\n",
             fg, bg, sf, ac, at, dg, ok, fc, h[0], h[1], h[2]);
    return css;
}

/* the pixels as an SxImage (the picture reader, pic.c, reads them: one PNG and one SVG reader) */
static SxImage *image_of(SxApp *app, uint32_t *px, int w, int h)
{
    if (!px)
        return NULL;
    SxImage *im = sx_image_new(app, px, w, h);
    free(px);
    return im;
}

SxImage *sx_image_load(SxApp *app, const char *path, int size)
{
    const char *dot = strrchr(path, '.');
    int w = 0, h = 0;
    uint32_t *px = NULL;                /* read first: w and h are known only after */
    if (dot && !strcasecmp(dot, ".svg"))
        px = sx_svg_pixels(path, size > 0 ? size : 48, theme_css(app), &w, &h);
    else if (dot && !strcasecmp(dot, ".png"))
        px = sx_png_pixels(path, &w, &h);
    return image_of(app, px, w, h);
}

/* the letter a program is known by: the first letter or digit of its name, small */
static char first_char(const char *label)
{
    for (const char *s = label ? label : ""; *s; s++)
        if ((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9'))
            return *s;
        else if (*s >= 'A' && *s <= 'Z')
            return (char) (*s - 'A' + 'a');
    return 0;
}

SxImage *sx_icon_letter(SxApp *app, const char *label, int size, char letter[2])
{
    char c = first_char(label);
    if (letter) {                               /* for writing it, when there's no picture */
        letter[0] = c >= 'a' && c <= 'z' ? (char) (c - 'a' + 'A') : c;
        letter[1] = 0;
    }
    if (!c)
        return NULL;
    bases();
    for (int i = 0; i < N_BASES; i++) {         /* slynx's letters/<c>.svg */
        char p[1100];
        snprintf(p, sizeof p, "%s/slynx/%s/letters/%c.svg", BASES[i], size > 48 ? "scalable-light" : "scalable", c);
        if (access(p, R_OK) == 0)
            return sx_image_load(app, p, size);
    }
    return NULL;
}

SxImage *sx_icon_load(SxApp *app, const char *name, int size)
{
    char path[1600];
    if (!sx_icon_path(app, name, size, path, sizeof path))
        return NULL;
    return sx_image_load(app, path, size);
}

/* ---- which icon a file gets: by its ending, else by what kind shared-mime-info says it is ---- */
const char *sx_icon_for_file(const char *path, int is_dir)
{
    if (is_dir)
        return "folder";
    static const struct {
        const char *ext, *icon;
    } T[] = {
        /* text and code */
        { "pdf", "application-pdf" }, { "txt", "text-x-generic" }, { "md", "text-markdown" },
        { "markdown", "text-markdown" }, { "log", "text-x-log" }, { "patch", "text-x-patch" }, { "diff", "text-x-patch" },
        { "c", "text-x-csrc" }, { "h", "text-x-chdr" }, { "cc", "text-x-c++src" }, { "cpp", "text-x-c++src" },
        { "cxx", "text-x-c++src" }, { "hpp", "text-x-chdr" }, { "py", "text-x-python" }, { "sh", "text-x-script" },
        { "bash", "text-x-script" }, { "html", "text-html" }, { "htm", "text-html" }, { "css", "text-css" },
        { "js", "text-x-javascript" }, { "mjs", "text-x-javascript" }, { "json", "application-json" },
        { "xml", "text-xml" }, { "php", "application-x-php" }, { "go", "text-x-go" }, { "rs", "text-rust" },
        { "lua", "text-x-lua" }, { "java", "text-x-java" }, { "cs", "text-x-csharp" }, { "pl", "text-x-perl" },
        { "pm", "text-x-perl" }, { "rb", "text-x-ruby" }, { "tex", "text-x-tex" }, { "sql", "application-sql" },
        { "mk", "text-x-makefile" }, { "o", "application-x-object" }, { "so", "application-x-sharedlib" },
        /* documents */
        { "doc", "application-msword" }, { "docx", "application-msword" },
        { "odt", "application-vnd.oasis.opendocument.text" }, { "rtf", "application-rtf" },
        { "xls", "x-office-spreadsheet" }, { "xlsx", "x-office-spreadsheet" },
        { "ods", "application-vnd.oasis.opendocument.spreadsheet" }, { "csv", "text-csv" },
        { "ppt", "x-office-presentation" }, { "pptx", "x-office-presentation" },
        { "odp", "application-vnd.oasis.opendocument.presentation" }, { "epub", "application-epub+zip" },
        { "svg", "image-svg+xml" }, { "xcf", "image-x-xcf" },
        /* archives and packages */
        { "zip", "application-zip" }, { "tar", "application-x-tar" }, { "tgz", "application-x-compressed-tar" },
        { "txz", "application-x-slackware-package" }, { "gz", "application-gzip" }, { "xz", "application-x-xz" },
        { "bz2", "application-x-bzip" }, { "7z", "application-x-7z-compressed" }, { "rar", "application-x-rar" },
        { "zst", "application-x-zstd-compressed-tar" }, { "deb", "application-x-deb" }, { "rpm", "application-x-rpm" },
        { "appimage", "application-x-appimage" },
        /* the rest */
        { "iso", "application-x-cd-image" }, { "ttf", "font-ttf" }, { "otf", "font-otf" },
        { "exe", "application-x-ms-dos-executable" }, { "torrent", "application-x-bittorrent" },
        { "desktop", "application-x-desktop" }, { "sqlite", "application-x-sqlite3" }, { "db", "application-x-sqlite3" },
        { "blend", "application-x-blender" }, { "part", "application-x-partial-download" },
    };
    const char *base = strrchr(path, '/'), *dot;
    base = base ? base + 1 : path;
    dot = strrchr(base, '.');
    const char *e = dot && dot != base ? dot + 1 : "";
    static const char *TARS[] = { ".tar.gz", ".tar.xz", ".tar.bz2", ".tar.zst", ".tar.lz", ".tar.lzma" };
    size_t bl = strlen(base);
    for (size_t i = 0; i < sizeof TARS / sizeof TARS[0]; i++)   /* two endings: a packed tar */
        if (bl > strlen(TARS[i]) && !strcasecmp(base + bl - strlen(TARS[i]), TARS[i]))
            return "application-x-compressed-tar";
    for (size_t i = 0; *e && i < sizeof T / sizeof T[0]; i++)
        if (!strcasecmp(e, T[i].ext))
            return T[i].icon;
    char m[128];
    sx_mime_by_name(path, m, sizeof m);
    static const struct {
        const char *prefix, *icon;
    } FAMILY[] = {
        { "image/", "image-x-generic" }, { "video/", "video-x-generic" }, { "audio/", "audio-x-generic" },
        { "font/", "font-x-generic" }, { "text/", "text-x-generic" },
    };
    for (size_t i = 0; *m && i < sizeof FAMILY / sizeof FAMILY[0]; i++)
        if (!strncmp(m, FAMILY[i].prefix, strlen(FAMILY[i].prefix)))
            return FAMILY[i].icon;
    if (strstr(m, "compressed") || strstr(m, "archive") || strstr(m, "-tar"))
        return "package-x-generic";
    struct stat st;
    if (stat(path, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & S_IXUSR))
        return "application-x-executable";
    return "text-x-generic";
}
