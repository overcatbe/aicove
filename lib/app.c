/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The connection to X, the theme, the scale, the input method and the event loop. */
#define _GNU_SOURCE                    /* program_invocation_short_name */
#include <errno.h>
#include "slynx.h"
#ifdef AICOVE_STANDALONE
int sx_desktop_event(Display *dpy, const XEvent *ev);
#endif
#include <unistd.h>
#include <limits.h>
#include <dirent.h>
#include <X11/Xresource.h>
#include <locale.h>
#include <signal.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <time.h>

void sx_theme_load(SxApp *app);                     /* theme.c */
void sx_window_event(SxWindow *w, XEvent *ev);      /* window.c */
void sx_window_flush(SxWindow *w);
void sx_window_destroy(SxWindow *w);

/* What the desktop says the screen's dpi is (the Xft.dpi resource, set by xrdb or an XSETTINGS
 * daemon), divided by 96. Nothing set = 1. We never guess from the monitor's physical size:
 * plenty of people run a sharp screen unscaled on purpose. */
static double desktop_scale(Display *dpy)
{
    double scale = 1;
    char *rms = XResourceManagerString(dpy);
    if (!rms)
        return scale;
    XrmInitialize();
    XrmDatabase db = XrmGetStringDatabase(rms);
    char *type;
    XrmValue v;
    if (XrmGetResource(db, "Xft.dpi", "Xft.Dpi", &type, &v) && v.addr) {
        double dpi = atof(v.addr);
        if (dpi > 0)
            scale = dpi / 96;
    }
    XrmDestroyDatabase(db);
    return scale;
}

/* A font as the theme says: at the scale, and drawn the way font-antialias / font-hinting /
 * font-subpixel say. Those go into the name itself, so they win over fontconfig's system rules
 * (Slackware's /etc/fonts says "antialias" for everything, for example). */
void sx_font_name(SxApp *app, const char *spec, char *out, size_t n)
{
    static const char *const HINT[] = { "none", "slight", "medium", "full" };
    static const char *const RGBA[] = { "none", "rgb", "bgr", "vrgb", "vbgr" };
    int hint = 1, rgba = 0;
    const char *v = sx_theme_get("font-hinting");
    for (int i = 0; v && i < 4; i++)
        if (!strcasecmp(v, HINT[i]))
            hint = i;
    v = sx_theme_get("font-subpixel");
    for (int i = 0; v && i < 5; i++)
        if (!strcasecmp(v, RGBA[i]))
            rgba = i;
    v = sx_theme_get("font-antialias");
    int aa = !v || strcasecmp(v, "off") != 0;
    static const int RGBA_FC[] = { 5, 1, 2, 3, 4 };    /* FC_RGBA_NONE, _RGB, _BGR, _VRGB, _VBGR */
    snprintf(out, n, "%s:dpi=%g:antialias=%s:hinting=%s:hintstyle=%d:rgba=%d", spec, 96 * app->scale,
             aa ? "true" : "false", hint ? "true" : "false", hint, RGBA_FC[rgba]);
}

XftFont *sx_font_open(SxApp *app, const char *spec)
{
    char name[640];
    sx_font_name(app, spec, name, sizeof name);
    return XftFontOpenName(app->dpy, app->screen, name);
}

static XftFont *open_font(SxApp *app, const char *spec)
{
    XftFont *f = sx_font_open(app, spec);
    if (!f)                         /* fontconfig always finds *something*, but just in case */
        f = XftFontOpenName(app->dpy, app->screen, "sans-serif");
    return f;
}

/* the scale and the fonts, from the theme as it is now */
void sx_app_apply_theme(SxApp *app)
{
    app->theme_serial++;
    app->scale = app->theme.scale > 0 ? app->theme.scale : desktop_scale(app->dpy);
    /* the fonts again only when they (or the scale) changed: a colour needs no new fonts, and
     * opening three is what made dragging the colour wheel slow */
    static char was[4][256];
    char drawn[256];                    /* how fonts are drawn: also a reason to open them again */
    snprintf(drawn, sizeof drawn, "%s|%s|%s|%s", sx_theme_get("font-antialias") ? sx_theme_get("font-antialias") : "",
             sx_theme_get("font-hinting") ? sx_theme_get("font-hinting") : "",
             sx_theme_get("font-subpixel") ? sx_theme_get("font-subpixel") : "",
             sx_theme_get("font-fallback") ? sx_theme_get("font-fallback") : "");
    static double was_scale;
    static int was_sizes[4] = { -1, -1, -1, -1 };
    const SxTheme *t = &app->theme;
    int sizes[4] = { t->padding, t->spacing, t->border_width, t->radius };
    int fonts_same = app->font && was_scale == app->scale && !strcmp(was[0], t->font) &&
                     !strcmp(was[1], t->font_heading) && !strcmp(was[2], t->font_small) && !strcmp(was[3], drawn);
    int same = fonts_same && !memcmp(sizes, was_sizes, sizeof sizes);
    memcpy(was_sizes, sizes, sizeof sizes);
    snprintf(was[0], sizeof was[0], "%s", app->theme.font);
    snprintf(was[1], sizeof was[1], "%s", app->theme.font_heading);
    snprintf(was[2], sizeof was[2], "%s", app->theme.font_small);
    snprintf(was[3], sizeof was[3], "%s", drawn);
    was_scale = app->scale;
    if (fonts_same) {
        for (int i = 0; i < app->n_windows; i++) {
            if (!same)
                sx_window_relayout(app->windows[i]);   /* padding, spacing … changed */
            sx_window_redraw(app->windows[i]);
        }
        return;
    }
    if (app->font) {
        XftFontClose(app->dpy, app->font);
        XftFontClose(app->dpy, app->font_heading);
        XftFontClose(app->dpy, app->font_small);
        XftFontClose(app->dpy, app->font_bold);
        sx_text_fonts_changed(app->dpy);    /* what was remembered was for the old fonts */
    }
    /* "size=" fonts grow with the dpi we hand fontconfig; "pixelsize=" fonts (bitmap ones like
     * Terminus) stay exactly the size you asked for */
    app->font = open_font(app, app->theme.font);
    app->font_heading = open_font(app, app->theme.font_heading);
    app->font_small = open_font(app, app->theme.font_small);
    char bold[300];
    snprintf(bold, sizeof bold, "%s:weight=bold", app->theme.font);
    app->font_bold = open_font(app, bold);
    for (int i = 0; i < app->n_windows; i++) {
        sx_window_relayout(app->windows[i]);
        sx_window_redraw(app->windows[i]);
    }
}

/* ---- see-through windows ---- */
int sx_argb_visual(SxApp *app)
{
    if (app->argb_visual)
        return 1;
    XVisualInfo tpl = { .screen = app->screen, .depth = 32, .class = TrueColor }, *vi;
    int n = 0;
    vi = XGetVisualInfo(app->dpy, VisualScreenMask | VisualDepthMask | VisualClassMask, &tpl, &n);
    for (int i = 0; i < n && !app->argb_visual; i++) {
        XRenderPictFormat *f = XRenderFindVisualFormat(app->dpy, vi[i].visual);
        if (f && f->type == PictTypeDirect && f->direct.alphaMask) {
            app->argb_visual = vi[i].visual;
            app->argb_format = f;
            app->argb_cmap = XCreateColormap(app->dpy, app->root, vi[i].visual, AllocNone);
        }
    }
    if (vi)
        XFree(vi);
    return app->argb_visual != NULL;
}

int sx_use_argb(SxApp *app)
{
    app->argb_windows = sx_argb_visual(app);
    return app->argb_windows;
}

/* the 32-bit visual is A R G B, 8 bits each (the only one X servers offer) */
unsigned long sx_argb_pixel(const XftColor *c)
{
    return (unsigned long) (c->color.alpha >> 8) << 24 | (unsigned long) (c->color.red >> 8) << 16 |
           (unsigned long) (c->color.green >> 8) << 8 | (unsigned long) (c->color.blue >> 8);
}

/* X's errors: Xlib's own answer is to end the program. Most come from a window that went away
 * between asking and answering (a title asked of a window that just closed): nothing to die of.
 * Said in the log (once per kind) and carried on. Programs that want them (slynx-wm) set their own. */
static int x_error(Display *d, XErrorEvent *e)
{
    static unsigned char said[256][8];
    unsigned code = e->error_code, op = e->request_code;
    if (!said[code & 255][op & 7]) {
        said[code & 255][op & 7] = 1;
        char text[128] = "";
        XGetErrorText(d, e->error_code, text, sizeof text);
        fprintf(stderr, "%s: X error %s (request %u) about 0x%lx; carrying on\n",
                program_invocation_short_name, text, op, e->resourceid);
    }
    return 0;
}

/* The language (slynxsys → Appearance → Language), ~/.config/slynx/language: lang = system | en | de …
 * Only the locale's characters and its messages: numbers keep their dot (LC_NUMERIC stays C), or the
 * settings files would get "1,5" and read it back as 1. */
static char LANG_CHOSEN[32];

const char *sx_language(void)
{
    return LANG_CHOSEN[0] ? LANG_CHOSEN : NULL;
}

void sx_language_init(void)
{
    static int done;
    if (done)
        return;
    done = 1;
    /* the keyboard's characters come in the locale's encoding (UTF-8 here); without this, X's
     * input method can't turn dead keys and compose into ä ö ü */
    setlocale(LC_CTYPE, "");
    setlocale(LC_MESSAGES, "");
    const char *l = sx_setting_get("language", "lang");
    int ok = l && *l && strcmp(l, "system") && strlen(l) < sizeof LANG_CHOSEN;
    for (const char *c = l; ok && *c; c++)          /* de, de_AT, el, sr@latin, pirate-salty: nothing else */
        ok = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || *c == '_' || *c == '@' || *c == '-';
    /* slynx IS the system: nothing chosen (or the old "system") is English, and LANGUAGE is
     * always set, so one inherited from a session that spoke LOLCAT can't stay behind */
    if (!ok)
        l = "en";
    {
        snprintf(LANG_CHOSEN, sizeof LANG_CHOSEN, "%s", l);
        /* gettext takes LANGUAGE before LANG, but not in the C locale, and glibc counts C.UTF-8 as
         * C too (millerX, rizitis #5): then the messages need a real locale. Programs started from
         * slynx get LANGUAGE too, so they speak the same language */
        setenv("LANGUAGE", LANG_CHOSEN, 1);
        const char *m = setlocale(LC_MESSAGES, NULL);
        if (!m || !strcmp(m, "C") || !strcmp(m, "POSIX") || !strncasecmp(m, "C.", 2)) {
            static const char *const REAL[] = { "en_US.UTF-8", "en_GB.UTF-8", "C.UTF-8" };
            for (size_t i = 0; i < sizeof REAL / sizeof REAL[0] && !setlocale(LC_MESSAGES, REAL[i]); i++)
                ;
        }
    }
    bindtextdomain("slynx", SLYNX_LOCALEDIR);       /* only the installed ones: no .mo from elsewhere */
    bind_textdomain_codeset("slynx", "UTF-8");
    textdomain("slynx");
}

/* the languages installed for slynx (de, el, and the fun ones if they were installed): the folders
 * of SLYNX_LOCALEDIR that hold LC_MESSAGES/slynx.mo, sorted; how many */
static int by_name(const void *a, const void *b)
{
    return strcmp((const char *) a, (const char *) b);
}

/* the language slynx speaks now, as a folder name: the one chosen in slynxsys (de, pirate …), else
 * the system's (de_AT.UTF-8 → de_AT; the caller tries de after it); "" for English/C */
const char *sx_language_code(void)
{
    static char code[32];
    sx_language_init();
    if (*LANG_CHOSEN && strcmp(LANG_CHOSEN, "en"))
        snprintf(code, sizeof code, "%s", LANG_CHOSEN);
    else if (*LANG_CHOSEN)
        code[0] = 0;
    else {
        const char *m = setlocale(LC_MESSAGES, NULL);
        snprintf(code, sizeof code, "%s", m ? m : "");
        code[strcspn(code, ".@")] = 0;
        if (!strcmp(code, "C") || !strcmp(code, "POSIX") || !strncmp(code, "en", 2))
            code[0] = 0;
    }
    return code;
}

const char *sx_tr(const char *text)
{
    return text && *text ? gettext(text) : (text ? text : "");
}

int sx_languages(char (*out)[32], int max)
{
    DIR *d = opendir(SLYNX_LOCALEDIR);
    struct dirent *e;
    int n = 0;
    while (d && n < max && (e = readdir(d))) {
        char mo[PATH_MAX];
        if (e->d_name[0] == '.' || strlen(e->d_name) >= 32)
            continue;
        snprintf(mo, sizeof mo, "%s/%s/LC_MESSAGES/slynx.mo", SLYNX_LOCALEDIR, e->d_name);
        if (!access(mo, R_OK))
            snprintf(out[n++], 32, "%s", e->d_name);
    }
    if (d)
        closedir(d);
    qsort(out, (size_t) n, sizeof *out, by_name);
    return n;
}

SxApp *sx_open(void)
{
    sx_language_init();
    XSetLocaleModifiers("");
    /* a launcher that ignores SIGCHLD passes that on to what it starts; then we couldn't wait
     * for our own helpers (xrdb, xinput …) and every pclose would look like a failure */
    signal(SIGCHLD, SIG_DFL);
    sx_crash_log();                 /* a crash says where, in ~/.local/state/slynx/crash.log */

    XSetErrorHandler(x_error);
    SxApp *app = calloc(1, sizeof *app);
    app->dpy = XOpenDisplay(NULL);
    if (!app->dpy) {
        fprintf(stderr, "slynx: cannot open the display (is $DISPLAY set?)\n");
        free(app);
        return NULL;
    }
    app->screen = DefaultScreen(app->dpy);
    app->root = RootWindow(app->dpy, app->screen);
    XSelectInput(app->dpy, app->root, PropertyChangeMask);     /* to hear about a saved theme */
    app->visual = DefaultVisual(app->dpy, app->screen);
    app->cmap = DefaultColormap(app->dpy, app->screen);
    app->depth = DefaultDepth(app->dpy, app->screen);
    app->format = XRenderFindVisualFormat(app->dpy, app->visual);
    app->wm_delete = XInternAtom(app->dpy, "WM_DELETE_WINDOW", False);
    app->im = XOpenIM(app->dpy, NULL, NULL, NULL);
    app->n_watch = 0;
    sx_touch_init(app);             /* fingers vs. the mouse (touch.c); nothing changes for the mouse */
    sx_theme_load(app);
    sx_app_apply_theme(app);
    return app;
}

void sx_close(SxApp *app)
{
    while (app->n_windows)
        sx_window_destroy(app->windows[0]);
    XftFontClose(app->dpy, app->font);
    XftFontClose(app->dpy, app->font_heading);
    XftFontClose(app->dpy, app->font_small);
    XftFontClose(app->dpy, app->font_bold);
    if (app->im)
        XCloseIM(app->im);
    XCloseDisplay(app->dpy);        /* frees the colours and everything else we had on the server */
    free(app);
}

int sx_px(SxApp *app, int px)
{
    return (int) lround(px * app->scale);
}

/* One loop for all windows: take an event, hand it to its window, then draw what changed and
 * close what asked to be closed. */
int sx_watch(SxApp *app, int fd, void (*ready)(SxApp *app, void *data), void *data)
{
    for (int i = 0; i < app->n_watch; i++)
        if (app->watch[i].fd == fd) {
            app->watch[i].ready = ready, app->watch[i].data = data;
            return 1;
        }
    if (fd < 0 || app->n_watch >= (int) (sizeof app->watch / sizeof app->watch[0])) {
        fprintf(stderr, "slynx: no room to watch one more file (%d already)\n", app->n_watch);
        return 0;
    }
    app->watch[app->n_watch++] = (struct SxWatch) { fd, ready, data };
    return 1;
}

void sx_unwatch(SxApp *app, int fd)
{
    for (int i = 0; i < app->n_watch; i++)
        if (app->watch[i].fd == fd) {
            app->watch[i] = app->watch[--app->n_watch];
            return;
        }
}

/* ---- timers: do this in so many milliseconds (once) ---- */
#define MAX_TIMERS 32
static struct {
    long long when;                 /* monotonic, in ms */
    void (*cb)(SxApp *app, void *data);
    void *data;
    int id;
} TIMERS[MAX_TIMERS];
static int N_TIMERS, NEXT_ID = 1;

static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long) t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int sx_after(SxApp *app, int ms, void (*cb)(SxApp *app, void *data), void *data)
{
    (void) app;
    if (N_TIMERS == MAX_TIMERS)
        return 0;
    TIMERS[N_TIMERS++] = (typeof(TIMERS[0])) { now_ms() + ms, cb, data, NEXT_ID };
    return NEXT_ID++;
}

void sx_after_cancel(SxApp *app, int id)
{
    (void) app;
    for (int i = 0; i < N_TIMERS; i++)
        if (TIMERS[i].id == id) {
            TIMERS[i] = TIMERS[--N_TIMERS];
            return;
        }
}

/* the ones whose time has come; each runs once (it may set a new one) */
static void run_timers(SxApp *app)
{
    long long now = now_ms();
    for (int i = 0; i < N_TIMERS;) {
        if (TIMERS[i].when > now) {
            i++;
            continue;
        }
        typeof(TIMERS[0]) t = TIMERS[i];
        TIMERS[i] = TIMERS[--N_TIMERS];
        t.cb(app, t.data);
        for (int k = 0; k < app->n_windows; k++)
            sx_window_flush(app->windows[k]);
    }
}

/* Wait until X has something for us, the watched file is readable (a terminal's output), or a
 * timer is due. */
static int wait_for_x(SxApp *app)
{
    for (;;) {
        if (app->quit)
            return 0;
        run_timers(app);
        if (XPending(app->dpy))
            return 1;
        if ((!app->n_windows && !app->stay) || app->quit)
            return 0;
        if (!app->n_watch && !N_TIMERS)
            return 1;               /* nothing else to wait for: XNextEvent waits */
        fd_set rd;
        FD_ZERO(&rd);
        int xfd = ConnectionNumber(app->dpy), top = xfd;
        FD_SET(xfd, &rd);
        for (int i = 0; i < app->n_watch; i++) {
            FD_SET(app->watch[i].fd, &rd);
            if (app->watch[i].fd > top)
                top = app->watch[i].fd;
        }
        struct timeval tv, *wait = NULL;
        if (N_TIMERS) {
            long long first = TIMERS[0].when;
            for (int i = 1; i < N_TIMERS; i++)
                if (TIMERS[i].when < first)
                    first = TIMERS[i].when;
            long long ms = first - now_ms();
            if (ms < 0)
                ms = 0;
            tv = (struct timeval) { (time_t) (ms / 1000), (suseconds_t) (ms % 1000 * 1000) };
            wait = &tv;
        }
        if (select(top + 1, &rd, NULL, NULL, wait) < 0)
            continue;
        int any = 0;
        for (int i = 0; i < app->n_watch; i++)
            if (FD_ISSET(app->watch[i].fd, &rd) && app->watch[i].ready) {
                app->watch[i].ready(app, app->watch[i].data);
                any = 1;
            }
        if (any)
            for (int i = 0; i < app->n_windows; i++)
                sx_window_flush(app->windows[i]);
    }
}

void sx_main(SxApp *app)
{
    while ((app->n_windows || app->stay) && !app->quit) {
        if (!wait_for_x(app))
            break;
        XEvent ev;
        XNextEvent(app->dpy, &ev);
        if (sx_touch_event(app, &ev))       /* a finger went down, moved or came up (touch.c) */
            continue;
        if (XFilterEvent(&ev, None))        /* the input method's own business (a dead key …) */
            continue;
        if (sx_touch_mark(app, &ev))        /* this pointer event: from a finger? (sx_finger) */
            continue;
        if (sx_clip_event(app, &ev)) {      /* someone pastes what we copied, or our paste came */
            /* a paste that came changed a field: shown now, not at the next mouse move */
            if (!XPending(app->dpy))
                for (int i = 0; i < app->n_windows; i++)
                    sx_window_flush(app->windows[i]);
            continue;
        }
        char prog[64];
        if (sx_settings_event(app, &ev, prog, sizeof prog)) {   /* a program's settings were saved */
            if (!strcmp(prog, "touch")) {   /* touch mode on or off: every program's sizes (theme.c) */
                sx_theme_reload(app);
                if (app->on_theme)
                    app->on_theme(app, app->theme_data);
            }
            if (app->on_settings)
                app->on_settings(app, prog, app->settings_data);
            continue;
        }
#ifdef AICOVE_STANDALONE
        if (sx_desktop_event(app->dpy, &ev)) {   /* the desktop's theme or font changed (desktop.c) */
            sx_theme_reload(app);
            if (app->on_theme)
                app->on_theme(app, app->theme_data);
            continue;
        }
#endif
        if (sx_theme_event(app, &ev)) {     /* someone saved the theme: follow it */
            sx_theme_reload(app);
            if (app->on_theme)
                app->on_theme(app, app->theme_data);
            continue;
        }
        int mine = 0;
        for (int i = 0; i < app->n_windows; i++)
            if (app->windows[i]->win == ev.xany.window) {
                sx_window_event(app->windows[i], &ev);
                mine = 1;
                break;
            }
        if (!mine && app->on_other)
            app->on_other(app, &ev, app->other_data);
        /* only when nothing else is waiting: many changes, one paint */
        if (XPending(app->dpy))
            continue;
        for (int i = app->n_windows - 1; i >= 0; i--)
            if (app->windows[i]->closing)
                sx_window_destroy(app->windows[i]);
        for (int i = 0; i < app->n_windows; i++)
            sx_window_flush(app->windows[i]);
    }
}
