/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A window and its widgets: who is under the mouse, who was pressed, who has the keyboard.
 * Everything is drawn into the window's canvas and shown in one go (no flicker). */
#define _GNU_SOURCE                    /* program_invocation_short_name */
#include "slynx.h"
#include <X11/Xatom.h>
#include <errno.h>
#include <X11/keysym.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void sx_app_apply_theme(SxApp *app);

static long event_mask(SxWindow *w)
{
    long m = ExposureMask | StructureNotifyMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask |
             PointerMotionMask | LeaveWindowMask | FocusChangeMask;
    if (w->ic) {
        long im_mask = 0;               /* what the input method wants to see as well */
        XGetICValues(w->ic, XNFilterEvents, &im_mask, NULL);
        m |= im_mask;
    }
    return m;
}

static SxWindow *create(SxApp *app, int x, int y, int width, int height, int popup, SxPaint paint,
                        SxLayout layout, void *data)
{
    if (app->n_windows == SX_MAX_WINDOWS)
        return NULL;
    SxWindow *w = calloc(1, sizeof *w);
    w->app = app;
    w->w = width;
    w->h = height;
    w->popup = popup;
    w->paint = paint;
    w->layout = layout;
    w->data = data;
    /* no background of our own (None): we always cover every pixel from the canvas, and the
     * server painting a background first is exactly what makes windows flicker.
     * A popup (a dropdown's list, a menu) is override-redirect: the window manager leaves it alone. */
    XSetWindowAttributes at = { .background_pixmap = None, .bit_gravity = NorthWestGravity,
                                .override_redirect = popup != 0, .save_under = popup != 0 };
    if (app->argb_windows && app->argb_visual && popup != SX_POPUP_MENU && popup != SX_POPUP_SUBMENU) {
        /* see-through-able: 32 bits with alpha; the compositor blends it over what's below */
        at.colormap = app->argb_cmap;
        at.border_pixel = 0;
        w->win = XCreateWindow(app->dpy, popup || !app->embed ? app->root : app->embed, x, y, width, height, 0, 32,
                               InputOutput, app->argb_visual,
                               CWBackPixmap | CWBitGravity | CWOverrideRedirect | CWSaveUnder | CWColormap |
                                   CWBorderPixel, &at);
        w->canvas.argb = 1;
    } else {
        w->win = XCreateWindow(app->dpy, popup || !app->embed ? app->root : app->embed, x, y, width, height, 0,
                               CopyFromParent, InputOutput,
                               CopyFromParent, CWBackPixmap | CWBitGravity | CWOverrideRedirect | CWSaveUnder,
                               &at);
    }
    /* WM_CLASS: the program's name (slynxedit, millerSX …), so a window manager, the tray and
     * slynxcontrol find its icon and .desktop by it */
    {
        char name[64];
        snprintf(name, sizeof name, "%s", program_invocation_short_name);
        XClassHint ch = { name, name };
        XSetClassHint(app->dpy, w->win, &ch);
    }
    if (popup) {                /* a menu, a list, a note: round corners like the windows (slynx-wm) */
        long ring = 1;          /* they draw a 1 px border, which then runs round the corners too */
        XChangeProperty(app->dpy, w->win, XInternAtom(app->dpy, "_SLYNX_ROUND", False), XA_CARDINAL, 32,
                        PropModeReplace, (unsigned char *) &ring, 1);
    }
    if (app->im)
        w->ic = XCreateIC(app->im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, w->win,
                          XNFocusWindow, w->win, NULL);
    XSelectInput(app->dpy, w->win, event_mask(w));
    app->windows[app->n_windows++] = w;
    return w;
}

void sx_set_title(SxApp *app, Window win, const char *utf8)
{
    Xutf8SetWMProperties(app->dpy, win, utf8, utf8, NULL, 0, NULL, NULL, NULL);
    Atom u8 = XInternAtom(app->dpy, "UTF8_STRING", False);
    int len = (int) strlen(utf8);
    XChangeProperty(app->dpy, win, XInternAtom(app->dpy, "_NET_WM_NAME", False), u8, 8, PropModeReplace,
                    (const unsigned char *) utf8, len);
    XChangeProperty(app->dpy, win, XInternAtom(app->dpy, "_NET_WM_ICON_NAME", False), u8, 8, PropModeReplace,
                    (const unsigned char *) utf8, len);
}

void sx_title_of(Display *dpy, Window win, char *out, size_t n)
{
    out[0] = 0;
    XTextProperty tp = { 0 };
    if (!(XGetTextProperty(dpy, win, &tp, XInternAtom(dpy, "_NET_WM_NAME", False)) && tp.nitems)) {
        if (tp.value)
            XFree(tp.value);
        tp.value = NULL;
        if (!XGetWMName(dpy, win, &tp) || !tp.nitems) {
            if (tp.value)
                XFree(tp.value);
            return;
        }
    }
    /* STRING, COMPOUND_TEXT or UTF8_STRING: all come out as UTF-8 */
    char **list = NULL;
    int count = 0;
    if (Xutf8TextPropertyToTextList(dpy, &tp, &list, &count) >= Success && count > 0 && list) {
        snprintf(out, n, "%s", list[0]);
        XFreeStringList(list);
    } else {
        snprintf(out, n, "%.*s", (int) tp.nitems, (char *) tp.value);
    }
    XFree(tp.value);
}

/* ---- window sizes: every window opens inside the screen's free area (one that doesn't fit at
 * 90 % of it); a named window (sx_window_new_named) opens at the size it had when it was
 * closed. Kept in ~/.config/aicove/windows, "name width height" a line, in pixels at scale 1 (so a
 * new scale keeps them in proportion). Read once, written when a named window or the program's
 * main window goes: read again first, so two programs (AIcove, its Settings) keep each other's. ---- */
#define MAX_SIZES 32
static struct {
    char name[32];
    int w, h, changed;
} SIZES[MAX_SIZES];
static int N_SIZES, SIZES_READ;

static int sizes_load(const char *path, char (*name)[32], int *w, int *h, int max)
{
    FILE *f = fopen(path, "r");
    int n = 0;
    char line[200];
    while (f && n < max && fgets(line, sizeof line, f))
        if (line[0] != '#' && sscanf(line, "%31s %d %d", name[n], &w[n], &h[n]) == 3 && w[n] > 0 && h[n] > 0)
            n++;
    if (f)
        fclose(f);
    return n;
}

static int size_find(const char *name)
{
    if (!SIZES_READ) {
        char p[1024], nm[MAX_SIZES][32];
        int w[MAX_SIZES], h[MAX_SIZES];
        sx_config_path("slynx/windows", p, sizeof p);
        N_SIZES = sizes_load(p, nm, w, h, MAX_SIZES);
        for (int i = 0; i < N_SIZES; i++) {
            snprintf(SIZES[i].name, sizeof SIZES[i].name, "%s", nm[i]);
            SIZES[i].w = w[i];
            SIZES[i].h = h[i];
            SIZES[i].changed = 0;
        }
        SIZES_READ = 1;
    }
    for (int i = 0; i < N_SIZES; i++)
        if (!strcmp(SIZES[i].name, name))
            return i;
    return -1;
}

/* a named window's size now, in pixels at scale 1 */
static void size_note(SxWindow *w)
{
    if (!w->name[0] || w->w <= 0 || w->h <= 0)
        return;
    double sc = w->app->scale > 0 ? w->app->scale : 1;
    int i = size_find(w->name), cw = (int) (w->w / sc + 0.5), ch = (int) (w->h / sc + 0.5);
    if (i < 0) {
        if (N_SIZES == MAX_SIZES)
            return;
        i = N_SIZES++;
        snprintf(SIZES[i].name, sizeof SIZES[i].name, "%s", w->name);
    } else if (SIZES[i].w == cw && SIZES[i].h == ch) {
        return;
    }
    SIZES[i].w = cw;
    SIZES[i].h = ch;
    SIZES[i].changed = 1;
}

static void sizes_save(void)
{
    int any = 0;
    for (int i = 0; i < N_SIZES; i++)
        any |= SIZES[i].changed;
    if (!any)
        return;
    char p[1024], tmp[1100], nm[MAX_SIZES][32];
    int w[MAX_SIZES], h[MAX_SIZES];
    sx_config_path("slynx/windows", p, sizeof p);
    int n = sizes_load(p, nm, w, h, MAX_SIZES);     /* what another program wrote meanwhile stays */
    for (int i = 0; i < N_SIZES; i++) {
        if (!SIZES[i].changed)
            continue;
        int at = -1;
        for (int k = 0; k < n && at < 0; k++)
            if (!strcmp(nm[k], SIZES[i].name))
                at = k;
        if (at < 0 && n < MAX_SIZES)
            snprintf(nm[at = n++], sizeof nm[0], "%s", SIZES[i].name);
        if (at >= 0) {
            w[at] = SIZES[i].w;
            h[at] = SIZES[i].h;
        }
    }
    sx_mkdirs_for(p, 0755);
    snprintf(tmp, sizeof tmp, "%s.new", p);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f, "# window sizes as they were closed: name width height (pixels at scale 1)\n");
    for (int k = 0; k < n; k++)
        fprintf(f, "%s %d %d\n", nm[k], w[k], h[k]);
    if (fclose(f) != 0 || rename(tmp, p) != 0) {
        unlink(tmp);
        return;
    }
    for (int i = 0; i < N_SIZES; i++)
        SIZES[i].changed = 0;
}

/* the screen's free area: the window manager's _NET_WORKAREA (without the panels), else the screen */
static void work_area(SxApp *app, int *aw, int *ah)
{
    *aw = DisplayWidth(app->dpy, app->screen);
    *ah = DisplayHeight(app->dpy, app->screen);
    Atom type;
    int fmt;
    unsigned long n = 0, after;
    unsigned char *p = NULL;
    if (XGetWindowProperty(app->dpy, app->root, XInternAtom(app->dpy, "_NET_WORKAREA", False), 0, 4, False,
                           XA_CARDINAL, &type, &fmt, &n, &after, &p) == Success && p && fmt == 32 && n >= 4) {
        long *v = (long *) p;
        if (v[2] > 0 && v[3] > 0 && v[2] <= *aw && v[3] <= *ah) {
            *aw = (int) v[2];
            *ah = (int) v[3];
        }
    }
    if (p)
        XFree(p);
}

static SxWindow *window_new(SxApp *app, const char *name, const char *title, int width, int height, int min_w,
                            int min_h, SxPaint paint, SxLayout layout, void *data, int map)
{
    int aw, ah, pw = sx_px(app, width), ph = sx_px(app, height), at = name && *name ? size_find(name) : -1;
    work_area(app, &aw, &ah);
    if (at >= 0) {                      /* as it was closed, within the free area */
        pw = sx_px(app, SIZES[at].w);
        ph = sx_px(app, SIZES[at].h);
        if (pw > aw)
            pw = aw;
        if (ph > ah)
            ph = ah;
    } else {                            /* the program's own size; one that doesn't fit: 90 % of the free area */
        if (pw > aw)
            pw = aw * 9 / 10;
        if (ph > ah)
            ph = ah * 9 / 10;
    }
    int mw = sx_px(app, min_w), mh = sx_px(app, min_h);
    if (mw > aw)
        mw = aw;
    if (mh > ah)
        mh = ah;
    if (pw < mw)
        pw = mw;
    if (ph < mh)
        ph = mh;
    SxWindow *w = create(app, 0, 0, pw, ph, 0, paint, layout, data);
    if (!w)
        return NULL;
    if (name && *name)
        snprintf(w->name, sizeof w->name, "%s", name);
    sx_set_title(app, w->win, title);
    XSizeHints *hints = XAllocSizeHints();        /* the smallest size the window manager may give us */
    hints->flags = PMinSize;
    hints->min_width = mw;
    hints->min_height = mh;
    XSetWMNormalHints(app->dpy, w->win, hints);
    XFree(hints);
    XSetWMProtocols(app->dpy, w->win, &app->wm_delete, 1);
    if (layout)
        layout(w, data);
    if (map)
        XMapWindow(app->dpy, w->win);
    w->dirty = 1;
    return w;
}

/* a window of ours to the front, also when it was minimized: the window manager is asked
 * (_NET_ACTIVE_WINDOW, as the program: restored, focused, raised); without one it's mapped and raised */
void sx_window_present(SxWindow *w)
{
    if (!w)
        return;
    SxApp *a = w->app;
    XMapRaised(a->dpy, w->win);
    XEvent e = { 0 };
    e.xclient.type = ClientMessage;
    e.xclient.window = w->win;
    e.xclient.message_type = XInternAtom(a->dpy, "_NET_ACTIVE_WINDOW", False);
    e.xclient.format = 32;
    e.xclient.data.l[0] = 1;            /* a program's own request */
    e.xclient.data.l[1] = CurrentTime;
    XSendEvent(a->dpy, a->root, False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
    XFlush(a->dpy);
}

SxWindow *sx_window_new(SxApp *app, const char *title, int width, int height, int min_w, int min_h,
                        SxPaint paint, SxLayout layout, void *data)
{
    return window_new(app, NULL, title, width, height, min_w, min_h, paint, layout, data, 1);
}

/* the same, and it opens at the size it had when it was last closed ("jobs", "settings" …) */
SxWindow *sx_window_new_named(SxApp *app, const char *name, const char *title, int width, int height, int min_w,
                              int min_h, SxPaint paint, SxLayout layout, void *data)
{
    return window_new(app, name, title, width, height, min_w, min_h, paint, layout, data, 1);
}

/* the same, not shown yet: for a window that must say what it is (a dock) before the window manager
 * first sees it; XMapWindow it after */
SxWindow *sx_window_new_hidden(SxApp *app, const char *title, int width, int height, int min_w, int min_h,
                               SxPaint paint, SxLayout layout, void *data)
{
    return window_new(app, NULL, title, width, height, min_w, min_h, paint, layout, data, 0);
}

SxWindow *sx_popup_new(SxApp *app, int x, int y, int width, int height, SxPaint paint, SxLayout layout,
                       void *data)
{
    /* keep it on the screen */
    int sw = DisplayWidth(app->dpy, app->screen), sh = DisplayHeight(app->dpy, app->screen);
    if (x + width > sw)
        x = sw - width;
    if (y + height > sh)
        y = sh - height;
    SxWindow *w = create(app, x < 0 ? 0 : x, y < 0 ? 0 : y, width, height, SX_POPUP_LIST, paint, layout, data);
    if (!w)
        return NULL;
    if (layout)
        layout(w, data);
    XMapRaised(app->dpy, w->win);
    w->dirty = 1;
    return w;
}

SxWindow *sx_bubble_new(SxApp *app, int x, int y, int width, int height, SxPaint paint, SxLayout layout,
                        void *data)
{
    SxWindow *w = create(app, x, y, width, height, SX_POPUP_BUBBLE, paint, layout, data);
    if (!w)
        return NULL;
    if (layout)
        layout(w, data);
    XMapRaised(app->dpy, w->win);
    w->dirty = 1;
    return w;
}

void sx_window_move(SxWindow *w, int x, int y, int width, int height)
{
    XMoveResizeWindow(w->app->dpy, w->win, x, y, (unsigned) width, (unsigned) height);
}

/* Without it a program ran on while one of its other windows was open, with the main window's
 * widgets freed: millerSX's folder watcher crashed into them (Checksums open, main window closed). */
void sx_window_main(SxWindow *w)
{
    w->app->main_win = w;
}

void sx_window_destroy(SxWindow *w)
{
    SxApp *app = w->app;
    if (w->name[0] || w == app->main_win) {     /* the sizes as they are: the program may end now */
        for (int i = 0; i < app->n_windows; i++)
            size_note(app->windows[i]);
        sizes_save();
    }
    if (w == app->main_win) {
        app->main_win = NULL;
        app->quit = 1;                  /* nothing of ours runs after this: no timer, no watch */
    }
    sx_drop_forget(w);
    if (w->on_destroy)
        w->on_destroy(w, w->data);
    for (int i = 0; i < w->n_widgets; i++) {
        SxWidget *wd = w->widgets[i];
        sx_tip_forget(wd);              /* its tooltip goes with it (tip.c) */
        if (wd->cls->destroy)
            wd->cls->destroy(wd);
        free(wd);
    }
    if (w->popup == SX_POPUP_LIST || w->popup == SX_POPUP_MENU) {
        XUngrabPointer(app->dpy, CurrentTime);
        XUngrabKeyboard(app->dpy, CurrentTime);
    }
    for (int i = 0; i < w->n_scrolls; i++)
        free(w->scrolls[i]);
    sx_canvas_free(&w->canvas);
    if (w->ic)
        XDestroyIC(w->ic);
    XDestroyWindow(app->dpy, w->win);
    for (int i = 0; i < app->n_windows; i++)
        if (app->windows[i] == w) {
            memmove(&app->windows[i], &app->windows[i + 1], (app->n_windows - i - 1) * sizeof app->windows[0]);
            app->n_windows--;
            break;
        }
    free(w);
}

void sx_window_close(SxWindow *w)
{
    w->closing = 1;
}

void sx_window_redraw(SxWindow *w)
{
    w->dirty = 1;
}

void sx_window_relayout(SxWindow *w)
{
    if (w->layout)
        w->layout(w, w->data);
    w->dirty = 1;
}

void sx_window_add(SxWindow *w, SxWidget *wd)
{
    if (w->n_widgets < SX_MAX_WIDGETS)
        w->widgets[w->n_widgets++] = wd;
    wd->win = w;
    w->dirty = 1;
}

/* f is a window inside one of ours that isn't ours (an embedded program's) */
static int has_embedded(SxApp *app, Window f)
{
    if (!f || f == PointerRoot)
        return 0;
    for (int i = 0; i < app->n_windows; i++)
        if (app->windows[i]->win == f)
            return 0;                   /* ours */
    Window r, parent = f, *kids;
    unsigned n;
    for (int depth = 0; depth < 8 && parent && parent != app->root; depth++) {
        if (!XQueryTree(app->dpy, parent, &r, &parent, &kids, &n))
            return 0;
        if (kids)
            XFree(kids);
        for (int i = 0; i < app->n_windows; i++)
            if (app->windows[i]->win == parent)
                return 1;
    }
    return 0;
}

void sx_window_focus(SxWindow *w, SxWidget *wd)
{
    if (w->focus == wd)
        return;
    if (w->focus)
        w->focus->focus = 0;
    w->focus = wd;
    if (wd)
        wd->focus = 1;
    if (wd && wd->scroll)
        sx_scroll_show(wd->scroll, wd);     /* the keyboard went somewhere you can't see: go there */
    w->dirty = 1;
    if (w->on_focus)
        w->on_focus(w, wd, w->data);
}

/* A page that is replaced takes its widgets with it. */
void sx_widget_destroy(SxWidget *wd)
{
    SxWindow *w = wd->win;
    sx_tip_forget(wd);
    if (w) {
        for (int i = 0; i < w->n_widgets; i++)
            if (w->widgets[i] == wd) {
                memmove(&w->widgets[i], &w->widgets[i + 1], (w->n_widgets - i - 1) * sizeof w->widgets[0]);
                w->n_widgets--;
                break;
            }
        if (w->hover == wd)
            w->hover = NULL;
        if (w->grab == wd)
            w->grab = NULL;
        if (w->focus == wd)
            w->focus = NULL;
        w->dirty = 1;
    }
    if (wd->cls->destroy)
        wd->cls->destroy(wd);
    free(wd->tip);
    free(wd);
}

static int in_region(SxScroll *s, int x, int y)
{
    return x >= s->x && y >= s->y && x < s->x + s->w && y < s->y + s->h;
}

static SxScroll *region_at(SxWindow *w, int x, int y)
{
    for (int i = 0; i < w->n_scrolls; i++)
        if (in_region(w->scrolls[i], x, y))
            return w->scrolls[i];
    return NULL;
}

/* how far one wheel click scrolls: three rows */
static int wheel_step(SxWindow *w)
{
    return 3 * sx_control_height(w->app);
}

/* the next (or previous) widget that takes the keyboard */
static void focus_step(SxWindow *w, int dir)
{
    int n = w->n_widgets, start = -1;
    for (int i = 0; i < n; i++)
        if (w->widgets[i] == w->focus)
            start = i;
    for (int k = 1; k <= n; k++) {
        int i = ((start + dir * k) % n + n) % n;
        SxWidget *wd = w->widgets[i];
        if (wd->focusable && wd->visible && !wd->disabled) {
            sx_window_focus(w, wd);
            return;
        }
    }
}

static SxWidget *widget_at(SxWindow *w, int x, int y)
{
    for (int i = w->n_widgets - 1; i >= 0; i--) {
        SxWidget *wd = w->widgets[i];
        if (wd->visible && x >= wd->x && y >= wd->y && x < wd->x + wd->w && y < wd->y + wd->h &&
            (!wd->scroll || in_region(wd->scroll, x, y)))
            return wd;
    }
    return NULL;
}

static void set_hover(SxWindow *w, SxWidget *wd)
{
    if (w->hover == wd)
        return;
    if (w->hover)
        w->hover->hover = 0;
    w->hover = wd && !wd->disabled ? wd : NULL;
    if (w->hover)
        w->hover->hover = 1;
    w->dirty = 1;
}

static void key(SxWindow *w, XKeyEvent *ev)
{
    char text[64] = "";
    KeySym ks = NoSymbol;
    int len;
    if (w->ic) {
        /* the input method turns keys into text: a dead key + a gives ä, compose too */
        Status st;
        len = Xutf8LookupString(w->ic, ev, text, sizeof text - 1, &ks, &st);
        if (st == XLookupKeySym || st == XLookupNone)
            len = 0;
        if (st == XLookupChars || st == XLookupNone)
            ks = NoSymbol;
    } else {
        len = XLookupString(ev, text, sizeof text - 1, &ks, NULL);     /* no input method: Latin-1 */
        if (len > 0) {
            char *u = sx_latin1_to_utf8(text, (size_t) len);
            if (u) {
                snprintf(text, sizeof text, "%s", u);
                len = (int) strlen(text);
                free(u);
            }
        }
    }
    text[len > 0 ? len : 0] = 0;
    if (w->on_key && w->on_key(w, ks, ev->state, w->data))
        return;
    if (ks == XK_Escape && w->popup == SX_POPUP_LIST) {
        sx_window_close(w);
        return;
    }
    if (w->focus && w->focus->cls->key && !w->focus->disabled &&
        w->focus->cls->key(w->focus, ks, text, ev->state))
        return;
    if (ks == XK_Tab || ks == XK_ISO_Left_Tab)
        focus_step(w, ks == XK_ISO_Left_Tab || (ev->state & ShiftMask) ? -1 : 1);
    else if ((ks == XK_Page_Up || ks == XK_Page_Down) && w->n_scrolls) {
        /* the region the keyboard is in, else the first one */
        SxScroll *s = w->focus && w->focus->scroll ? w->focus->scroll : w->scrolls[0];
        int page = s->h - sx_control_height(w->app);
        sx_scroll_to(s, s->offset + (ks == XK_Page_Down ? page : -page));
    }
}

void sx_window_event(SxWindow *w, XEvent *ev)
{
    SxApp *app = w->app;
    if (sx_drop_event(w, ev))           /* a file manager drops files on us */
        return;
    switch (ev->type) {
    case Expose:
        if (ev->xexpose.count == 0)
            w->dirty = 1;
        break;
    case MapNotify:
        if (w->popup == SX_POPUP_LIST || w->popup == SX_POPUP_MENU) {
            /* A list: everything comes to it, a click elsewhere closes it. A menu: its submenus
             * get their own events (owner_events), anything outside comes here. The mouse may
             * still be held by whoever started us (a right-click), so try for a moment. */
            Bool owner = w->popup == SX_POPUP_MENU;
            for (int i = 0; i < 50; i++) {
                if (XGrabPointer(app->dpy, w->win, owner, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                                 GrabModeAsync, GrabModeAsync, None, None, CurrentTime) == GrabSuccess)
                    break;
                usleep(10000);
            }
            for (int i = 0; i < 50; i++) {
                /* the keys all to us (owner_events False): with True, X would go on sending them to
                 * the window that has the focus (the program's), and Escape, the arrows, Enter
                 * would never reach the menu; the first menu passes them to its open submenu */
                if (XGrabKeyboard(app->dpy, w->win, False, GrabModeAsync, GrabModeAsync, CurrentTime) ==
                    GrabSuccess)
                    break;
                usleep(10000);
            }
        }
        break;
    case ConfigureNotify:
        if (ev->xconfigure.width != w->w || ev->xconfigure.height != w->h) {
            w->w = ev->xconfigure.width;
            w->h = ev->xconfigure.height;
            size_note(w);                   /* remembered in memory; written when it closes */
            sx_window_relayout(w);
        }
        break;
    case MotionNotify: {
        int x = ev->xmotion.x, y = ev->xmotion.y;
        if (app->finger && sx_touch_motion(w, &ev->xmotion))   /* a swipe, or a held finger (touch.c) */
            break;
        /* a press whose release never came here (the window was minimized, switched away from or
         * covered before the button went up): no button is down any more, so it's over */
        if ((w->grab || w->bar_drag) && !(ev->xmotion.state & (Button1Mask | Button2Mask | Button3Mask))) {
            w->bar_drag = NULL;
            if (w->grab) {
                SxWidget *wd = w->grab;
                w->grab = NULL;
                wd->pressed = 0;
                if (wd->cls->release)
                    wd->cls->release(wd, x - wd->x, y - wd->y, 0);
                w->dirty = 1;
            }
        }
        if (w->bar_drag) {
            SxScroll *s = w->bar_drag;
            int bx, by, bw, bh;
            if (sx_scroll_bar(s, &bx, &by, &bw, &bh)) {
                int track = s->h - 2 * sx_px(w->app, 2) - bh, range = s->content - s->h;
                if (track > 0)
                    sx_scroll_to(s, w->bar_offset + (int) ((long) (y - w->bar_from) * range / track));
            }
            break;
        }
        if (w->grab) {
            if (w->grab->cls->drag)
                w->grab->cls->drag(w->grab, x - w->grab->x, y - w->grab->y);
        } else {
            SxWidget *wd = widget_at(w, x, y);
            set_hover(w, wd);
            if (wd && wd->cls->motion && !wd->disabled)
                wd->cls->motion(wd, x - wd->x, y - wd->y);
            if (wd && wd->tip)              /* its tooltip (sx_widget_tip) */
                sx_tip(wd, wd->x, wd->y, wd->w, wd->h, wd->tip);
        }
        break;
    }
    case LeaveNotify:
        if (!w->grab)
            set_hover(w, NULL);
        break;
    case ButtonPress: {
        int x = ev->xbutton.x, y = ev->xbutton.y;
        if (!w->popup) {
            /* one window inside another (slynxedit's terminal): the keys go where the click was. X gives
             * them to the focus window, which the window manager only sets for the outer one */
            Window f;
            int rev;
            XGetInputFocus(app->dpy, &f, &rev);
            if (f != w->win && (app->embed || has_embedded(app, f)))
                XSetInputFocus(app->dpy, w->win, RevertToParent, ev->xbutton.time);
        }
        if (!w->popup || w->popup == SX_POPUP_BUBBLE) {
            /* a menu is open: its grab lets the program's own windows have their clicks (so its
             * submenus get theirs), so it never hears this one. A click into one of our windows
             * closes it, and does nothing else (as everywhere) */
            int closed = 0;
            for (int i = app->n_windows - 1; i >= 0; i--) {
                SxWindow *m = app->windows[i];
                if (m != w && m->popup == SX_POPUP_MENU && m->on_outside) {
                    m->on_outside(m, m->data);
                    closed = 1;
                    break;
                }
            }
            if (closed)
                break;
        }
        if (w->popup && (x < 0 || y < 0 || x >= w->w || y >= w->h)) {
            if (w->on_outside)
                w->on_outside(w, w->data);
            else
                sx_window_close(w);
            break;
        }
        if (w->keyboard) {          /* the mouse is back: the focus ring goes quiet */
            w->keyboard = 0;
            w->dirty = 1;
        }
        SxWidget *wd = widget_at(w, x, y);
        SxScroll *region = w->popup ? NULL : region_at(w, x, y);
        unsigned b = ev->xbutton.button;
        if (app->finger && b == Button1 && !w->popup && !app->replay) {
            /* a finger on something a swipe scrolls (a list, text, a page) is held back until it is
             * clear whether it taps, swipes or holds (touch.c); not on a scroll bar or on something
             * the finger drags itself (a slider) */
            int bx0, by0, bw0, bh0;
            int on_bar = region && sx_scroll_bar(region, &bx0, &by0, &bw0, &bh0) && x >= bx0 - sx_px(w->app, 4);
            int swipes = wd && !wd->disabled ? (wd->cls->swipe || (region && !wd->cls->drag)) : region != NULL;
            if (swipes && !on_bar) {
                sx_touch_hold(w, &ev->xbutton);
                break;
            }
        }
        if ((b == Button4 || b == Button5) && wd && wd->cls->scroll &&
            wd->cls->scroll(wd, x - wd->x, y - wd->y, b == Button4 ? -1 : 1)) {
            sx_widget_redraw(wd);           /* a list scrolling inside itself took it */
            break;
        }
        if (region && (b == Button4 || b == Button5) && !(wd && wd->focus && wd->cls->wheel)) {
            /* the wheel scrolls the page; a widget only gets it once it was clicked (a slider) */
            sx_scroll_to(region, region->offset + (b == Button5 ? wheel_step(w) : -wheel_step(w)));
            break;
        }
        int bx, by, bw, bh;
        if (region && b == Button1 && sx_scroll_bar(region, &bx, &by, &bw, &bh) && x >= bx - sx_px(w->app, 4)) {
            if (y < by || y >= by + bh)     /* on the track: jump there, then drag from it */
                sx_scroll_to(region, region->offset + (y < by ? -region->h : region->h));
            w->bar_drag = region;
            w->bar_from = y;
            w->bar_offset = region->offset;
            break;
        }
        if (!wd || wd->disabled)
            break;
        if (ev->xbutton.button <= 3) {
            w->grab = wd;
            wd->pressed = 1;
            if (wd->focusable)
                sx_window_focus(w, wd);
        }
        w->last_click = ev->xbutton.time;      /* before: a widget may compare it with the last one */
        if (wd->cls->press)
            wd->cls->press(wd, x - wd->x, y - wd->y, ev->xbutton.button);
        w->dirty = 1;
        if (app->finger && w->grab == wd)       /* held still a moment, it becomes a right-click */
            sx_touch_arm(w, &ev->xbutton);
        break;
    }
    case ButtonRelease:
        if (app->finger && sx_touch_released(w, &ev->xbutton))   /* a swipe, a long-press … (touch.c) */
            break;
        if (w->bar_drag && ev->xbutton.button == Button1) {
            w->bar_drag = NULL;
            break;
        }
        if (w->grab && ev->xbutton.button <= 3) {
            SxWidget *wd = w->grab;
            int x = ev->xbutton.x - wd->x, y = ev->xbutton.y - wd->y;
            int inside = x >= 0 && y >= 0 && x < wd->w && y < wd->h;
            w->grab = NULL;
            wd->pressed = 0;
            if (wd->cls->release)
                wd->cls->release(wd, x, y, inside);
            set_hover(w, widget_at(w, ev->xbutton.x, ev->xbutton.y));
            w->dirty = 1;
        }
        break;
    case KeyPress:
        if (!w->keyboard) {
            w->keyboard = 1;
            w->dirty = 1;
        }
        key(w, &ev->xkey);
        break;
    case FocusIn:
        if (w->ic)
            XSetICFocus(w->ic);
        if (w->on_xevent)
            w->on_xevent(w, ev, w->data);
        break;
    case FocusOut:
        if (w->ic)
            XUnsetICFocus(w->ic);
        if (w->on_xevent)
            w->on_xevent(w, ev, w->data);
        break;
    case ClientMessage:
        if ((Atom) ev->xclient.data.l[0] == app->wm_delete) {
            if (w->on_close)
                w->on_close(w, w->data);
            else
                sx_window_close(w);
        } else if (w->on_xevent) {          /* the program's own messages (to itself, too) */
            w->on_xevent(w, ev, w->data);
        }
        break;
    default:
        if (w->on_xevent)               /* the clipboard and other things a program handles itself */
            w->on_xevent(w, ev, w->data);
        break;
    }
}

/* paint it if something changed: the background first, then every widget, then show it */
void sx_window_flush(SxWindow *w)
{
    if (!w->dirty || w->closing)
        return;
    w->dirty = 0;
    SxApp *app = w->app;
    sx_canvas_resize(&w->canvas, app, w->win, w->w, w->h);
    sx_fill(&w->canvas, &app->theme.bg, 0, 0, w->w, w->h);
    if (w->paint)
        w->paint(w, &w->canvas, w->data);
    for (int i = 0; i < w->n_widgets; i++) {
        SxWidget *wd = w->widgets[i];
        if (wd->visible && wd->cls->paint && !wd->scroll && !wd->above)
            wd->cls->paint(wd, &w->canvas);
    }
    /* each scroll region: only what shows, cut at its edges, then its bar */
    for (int r = 0; r < w->n_scrolls; r++) {
        SxScroll *s = w->scrolls[r];
        sx_canvas_clip(&w->canvas, s->x, s->y, s->w, s->h);
        for (int i = 0; i < w->n_widgets; i++) {
            SxWidget *wd = w->widgets[i];
            if (wd->scroll == s && wd->visible && wd->cls->paint && wd->y < s->y + s->h && wd->y + wd->h > s->y)
                wd->cls->paint(wd, &w->canvas);
        }
        sx_canvas_unclip(&w->canvas);
        int bx, by, bw, bh;
        if (sx_scroll_bar(s, &bx, &by, &bw, &bh)) {
            XftColor thumb;
            sx_color_mix(app, &app->theme.bg, &app->theme.fg, w->bar_drag == s ? 45 : 25, &thumb);
            sx_rrect(&w->canvas, &thumb, bx, by, bw, bh, bw / 2);
        }
    }
    /* last, over everything: what floats (search hits under a field) */
    for (int i = 0; i < w->n_widgets; i++) {
        SxWidget *wd = w->widgets[i];
        if (wd->visible && wd->cls->paint && wd->above)
            wd->cls->paint(wd, &w->canvas);
    }
    sx_canvas_show(&w->canvas, w->win);
}
