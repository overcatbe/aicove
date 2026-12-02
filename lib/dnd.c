/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Files dragged and dropped: XDND (freedesktop drag and drop, version 5), the way file managers
 * (millerX, Thunar …), browsers and editors hand files over, both sides.
 *
 *   sx_window_take_drops(w, cb, data)   w says it takes files (XdndAware); cb gets the local paths
 *   sx_drop_where(w, &x, &y)            in cb: where in w they were dropped
 *   sx_drag_files(w, paths, n)          w gives files: a drag from now until the button goes up
 *                                       (Escape: none); 1 when someone took them
 *
 * Giving (sx_drag_files): the pointer is ours while it lasts; the window under it that says
 * XdndAware (looked for from the top, through window frames, past the compositor's overlay) gets
 * Enter, then Position as the pointer moves, with what the keys ask (Ctrl copy, Shift move, both
 * link, Alt ask), and answers Status; on release Drop, it asks for the list through XdndSelection
 * (we hand it text/uri-list) and says Finished. Our own windows take part through sx_window_event,
 * so a drop from millerSX into millerSX goes the same way.
 *
 * The talk: the source says Enter (with the kinds it has), then Position while the pointer moves,
 * and we answer Status (yes if it has text/uri-list); on Drop we ask for the list through the
 * XdndSelection, read it when it comes (SelectionNotify), turn file:// URIs into paths and say
 * Finished. Leave forgets it all. */
#define _GNU_SOURCE
#include "slynx.h"
#include <X11/Xatom.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/keysym.h>
#include <sys/select.h>
#include <sys/time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    SxWindow *w;
    void (*cb)(SxWindow *w, char **paths, int n, void *data);
    void *data;
    Window source;
    int has_uris;
    int x, y;                       /* the last position, root coordinates */
    Atom action;                    /* what the source asked for last (copy, move, link, ask) */
    void (*over)(SxWindow *w, int x, int y, int gone, void *data);   /* sx_window_drop_over */
    void *over_data;
    int awaiting;                   /* we asked for the dropped list: only that answer is taken */
} Drop;

#define MAX_DROPS 8
static Drop DROPS[MAX_DROPS];
static int NDROPS;
static Atom AWARE, ENTER, POSITION, STATUS, LEAVE, DROP, FINISHED, SELECTION, TYPELIST, URILIST, COPY, PROP;
static Atom MOVE, LINK, ASK, TARGETS;

static void atoms(Display *d)
{
    if (AWARE)
        return;
    AWARE = XInternAtom(d, "XdndAware", False);
    ENTER = XInternAtom(d, "XdndEnter", False);
    POSITION = XInternAtom(d, "XdndPosition", False);
    STATUS = XInternAtom(d, "XdndStatus", False);
    LEAVE = XInternAtom(d, "XdndLeave", False);
    DROP = XInternAtom(d, "XdndDrop", False);
    FINISHED = XInternAtom(d, "XdndFinished", False);
    SELECTION = XInternAtom(d, "XdndSelection", False);
    TYPELIST = XInternAtom(d, "XdndTypeList", False);
    URILIST = XInternAtom(d, "text/uri-list", False);
    COPY = XInternAtom(d, "XdndActionCopy", False);
    PROP = XInternAtom(d, "SLYNX_DROP", False);
    MOVE = XInternAtom(d, "XdndActionMove", False);
    LINK = XInternAtom(d, "XdndActionLink", False);
    ASK = XInternAtom(d, "XdndActionAsk", False);
    TARGETS = XInternAtom(d, "TARGETS", False);
}

void sx_window_take_drops(SxWindow *w, void (*cb)(SxWindow *w, char **paths, int n, void *data), void *data)
{
    if (NDROPS == MAX_DROPS)
        return;
    atoms(w->app->dpy);
    Atom version = 5;
    XChangeProperty(w->app->dpy, w->win, AWARE, XA_ATOM, 32, PropModeReplace, (unsigned char *) &version, 1);
    DROPS[NDROPS++] = (Drop) { w, cb, data, None, 0, 0, 0 };
}

static Drop *of(SxWindow *w)
{
    for (int i = 0; i < NDROPS; i++)
        if (DROPS[i].w == w)
            return &DROPS[i];
    return NULL;
}

void sx_window_drop_over(SxWindow *w, void (*cb)(SxWindow *w, int x, int y, int gone, void *data), void *data)
{
    Drop *dr = of(w);
    if (dr)
        dr->over = cb, dr->over_data = data;
}

/* where a drag is now, in the window (its over callback); gone: it left, or it was dropped */
static void over(Drop *dr, int gone)
{
    if (!dr->over)
        return;
    int wx = 0, wy = 0;
    Window child;
    if (!gone)
        XTranslateCoordinates(dr->w->app->dpy, dr->w->app->root, dr->w->win, dr->x, dr->y, &wx, &wy, &child);
    dr->over(dr->w, wx, wy, gone, dr->over_data);
}

static void tell(Display *d, Window to, Window from, Atom what, long l1, long l2, long l3, long l4)
{
    XEvent e = { 0 };
    e.xclient.type = ClientMessage;
    e.xclient.display = d;
    e.xclient.window = to;
    e.xclient.message_type = what;
    e.xclient.format = 32;
    e.xclient.data.l[0] = (long) from;
    e.xclient.data.l[1] = l1;
    e.xclient.data.l[2] = l2;
    e.xclient.data.l[3] = l3;
    e.xclient.data.l[4] = l4;
    XSendEvent(d, to, False, NoEventMask, &e);
    XFlush(d);
}

/* file:///a%20b (any host's part skipped) → "/a b", malloc'd; NULL when it isn't a local file */
static char *path_of(const char *uri)
{
    size_t n = strlen(uri) + 1;
    char *out = malloc(n);
    if (out && !sx_uri_path(uri, out, n)) {
        free(out);
        out = NULL;
    }
    return out;
}

/* 1 if it was ours */
int sx_drop_event(SxWindow *w, XEvent *ev)
{
    Drop *dr = of(w);
    if (!dr)
        return 0;
    Display *d = w->app->dpy;
    if (ev->type == ClientMessage) {
        Atom t = ev->xclient.message_type;
        Window src = (Window) ev->xclient.data.l[0];
        if (t == ENTER) {
            dr->source = src;
            dr->has_uris = 0;
            if (ev->xclient.data.l[1] & 1) {    /* more than three kinds: the list is a property */
                Atom type;
                int format;
                unsigned long n, left;
                unsigned char *got = NULL;
                if (XGetWindowProperty(d, src, TYPELIST, 0, 64, False, XA_ATOM, &type, &format, &n, &left, &got) == Success && got &&
                    format == 32) {             /* format 8 would be read 8 times past its end */
                    for (unsigned long i = 0; i < n; i++)
                        if (((Atom *) got)[i] == URILIST)
                            dr->has_uris = 1;
                    XFree(got);
                }
            } else {
                for (int i = 2; i < 5; i++)
                    if ((Atom) ev->xclient.data.l[i] == URILIST)
                        dr->has_uris = 1;
            }
            return 1;
        }
        if (t == POSITION) {                /* yes, with what was asked (what we do is the program's) */
            dr->x = (int) (ev->xclient.data.l[2] >> 16 & 0xffff);
            dr->y = (int) (ev->xclient.data.l[2] & 0xffff);
            Atom asked = (Atom) ev->xclient.data.l[4];
            Atom act = asked == MOVE || asked == LINK || asked == ASK ? asked : COPY;
            dr->action = act;
            tell(d, src, w->win, STATUS, dr->has_uris ? 1 : 0, 0, 0, dr->has_uris ? (long) act : 0);
            if (dr->has_uris)
                over(dr, 0);
            return 1;
        }
        if (t == LEAVE) {
            dr->source = None;
            over(dr, 1);
            return 1;
        }
        if (t == DROP) {
            over(dr, 1);
            if (!dr->has_uris || src != dr->source) {   /* a drop from one that never entered: nothing */
                tell(d, src, w->win, FINISHED, 0, 0, 0, 0);
                return 1;
            }
            dr->awaiting = 1;
            XConvertSelection(d, SELECTION, URILIST, PROP, w->win, (Time) ev->xclient.data.l[2]);
            XFlush(d);
            return 1;
        }
        return 0;
    }
    if (ev->type == SelectionNotify && ev->xselection.selection == SELECTION) {
        /* only the answer to our own request after a real drop (security review: any program could
         * set our property and send this, and millerSX moved or trashed the paths it named) */
        if (!dr || !dr->awaiting) {
            if (ev->xselection.property != None)
                XDeleteProperty(d, w->win, PROP);
            return 1;
        }
        dr->awaiting = 0;
        char **paths = NULL;
        int n = 0;
        if (ev->xselection.property != None) {
            Atom type;
            int format;
            unsigned long len, left;
            unsigned char *got = NULL;
            if (XGetWindowProperty(d, w->win, PROP, 0, 1 << 20, True, AnyPropertyType, &type, &format, &len, &left,
                                   &got) == Success && got) {
                char *s = strndup((char *) got, len), *save = NULL;
                for (char *line = strtok_r(s, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
                    if (*line == '#')
                        continue;
                    char *p = path_of(line);
                    if (p) {
                        paths = realloc(paths, sizeof *paths * (size_t) (n + 1));
                        paths[n++] = p;
                    }
                }
                free(s);
                XFree(got);
            }
        }
        if (dr->source)
            tell(d, dr->source, w->win, FINISHED, n > 0, n > 0 ? (long) COPY : 0, 0, 0);
        dr->source = None;
        if (n && dr->cb)
            dr->cb(w, paths, n, dr->data);
        for (int i = 0; i < n; i++)
            free(paths[i]);
        free(paths);
        return 1;
    }
    return 0;
}

void sx_drop_forget(SxWindow *w)
{
    for (int i = 0; i < NDROPS; i++)
        if (DROPS[i].w == w) {
            DROPS[i] = DROPS[--NDROPS];
            return;
        }
}

/* in the drop's cb: what the source asked: 0 copy, 1 move, 2 link, 3 ask (a right-button drag,
 * or Alt held over there) */
int sx_drop_action(SxWindow *w)
{
    Drop *dr = of(w);
    if (!dr)
        return 0;
    return dr->action == MOVE ? 1 : dr->action == LINK ? 2 : dr->action == ASK ? 3 : 0;
}

void sx_drop_where(SxWindow *w, int *x, int *y)
{
    Drop *dr = of(w);
    Window child;
    *x = *y = -1;
    if (dr)
        XTranslateCoordinates(w->app->dpy, w->app->root, w->win, dr->x, dr->y, x, y, &child);
}

/* ---- giving: a drag of our files ---- */
void sx_window_event(SxWindow *w, XEvent *ev);     /* window.c: our windows go on while we drag */
static int aware(Display *d, Window w, int *version)
{
    Atom type;
    int format;
    unsigned long n, left;
    unsigned char *v = NULL;
    int yes = XGetWindowProperty(d, w, AWARE, 0, 1, False, XA_ATOM, &type, &format, &n, &left, &v) == Success &&
              v && n == 1 && format == 32;
    if (yes)
        *version = (int) *(Atom *) v;
    if (v)
        XFree(v);
    return yes;
}

/* the window under x, y (root) that takes drops: from the top of the stack, past the compositor's
 * overlay and input-only windows (the WM's resize edges), then down through frames */
static Window target_at(Display *d, Window root, Window skip, int x, int y, int *version)
{
    Window r, parent, *kids = NULL, top = None;
    unsigned nk = 0;
    Window cow = XCompositeGetOverlayWindow(d, root);
    XCompositeReleaseOverlayWindow(d, root);
    if (!XQueryTree(d, root, &r, &parent, &kids, &nk))
        return None;
    for (int i = (int) nk - 1; i >= 0 && !top; i--) {
        XWindowAttributes wa;
        if (kids[i] == cow || kids[i] == skip || !XGetWindowAttributes(d, kids[i], &wa) ||
            wa.map_state != IsViewable || wa.class == InputOnly)
            continue;
        if (x >= wa.x && y >= wa.y && x < wa.x + wa.width + 2 * wa.border_width &&
            y < wa.y + wa.height + 2 * wa.border_width)
            top = kids[i];
    }
    if (kids)
        XFree(kids);
    for (Window w = top; w;) {
        if (aware(d, w, version))
            return w;
        Window child = None;
        int wx, wy;
        if (!XTranslateCoordinates(d, root, w, x, y, &wx, &wy, &child))
            break;
        w = child;
    }
    return None;
}

/* file:///a%20b: only letters, digits and -._~/ as they are */
static void add_uri(char **out, size_t *len, size_t *cap, const char *path)
{
    size_t need = *len + 7 + strlen(path) * 3 + 3;
    if (need > *cap) {
        *cap = need * 2;
        *out = realloc(*out, *cap);
    }
    *len += (size_t) sprintf(*out + *len, "file://");
    for (const unsigned char *p = (const unsigned char *) path; *p; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("-._~/", *p))
            (*out)[(*len)++] = (char) *p;
        else
            *len += (size_t) sprintf(*out + *len, "%%%02X", *p);
    }
    (*out)[(*len)++] = '\r';
    (*out)[(*len)++] = '\n';
    (*out)[*len] = 0;
}

static Atom action_of(unsigned state)
{
    int ctrl = state & ControlMask, shift = state & ShiftMask;
    /* Alt, or a drag with the right button (as millerX, Thunar): the drop asks what to do */
    return state & (Mod1Mask | Button3Mask) ? ASK : ctrl && shift ? LINK : shift ? MOVE : COPY;
}

int sx_drag_files(SxWindow *w, char *const *paths, int n)
{
    SxApp *app = w->app;
    Display *d = app->dpy;
    atoms(d);
    if (n <= 0)
        return 0;
    char *list = NULL;
    size_t len = 0, cap = 0;
    for (int i = 0; i < n; i++)
        add_uri(&list, &len, &cap, paths[i]);
    Window src = w->win;
    XSetSelectionOwner(d, SELECTION, src, CurrentTime);
    Cursor hand = XCreateFontCursor(d, 52);    /* XC_fleur: something's being carried */
    XGrabPointer(d, src, False, ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None, hand,
                 CurrentTime);
    XGrabKeyboard(d, src, False, GrabModeAsync, GrabModeAsync, CurrentTime);
    Window target = None;
    int version = 0, accepted = 0, dropped = 0, done = 0, took = 0;
    unsigned last_state = 0;
    int last_rx = 0, last_ry = 0;
    struct timeval until = { 0, 0 };
    while (!done) {
        /* the mouse held still over a target: its position again every 100 ms, so the target can act on
         * a pause (millerSX opens a folder held under a drag); our own window gets no timers meanwhile */
        if (!dropped && target && !XPending(d)) {
            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(ConnectionNumber(d), &fds);
            struct timeval wait = { 0, 100000 };
            if (select(ConnectionNumber(d) + 1, &fds, NULL, NULL, &wait) == 0) {
                tell(d, target, src, POSITION, 0, (long) last_rx << 16 | last_ry, (long) CurrentTime,
                     (long) action_of(last_state));
                continue;
            }
        }
        if (dropped) {                  /* waiting for Finished: not for ever */
            struct timeval now;
            gettimeofday(&now, NULL);
            if (timercmp(&now, &until, >))
                break;
            if (!XPending(d)) {
                fd_set fds;
                FD_ZERO(&fds);
                FD_SET(ConnectionNumber(d), &fds);
                struct timeval wait = { 0, 50000 };
                select(ConnectionNumber(d) + 1, &fds, NULL, NULL, &wait);
                continue;
            }
        }
        XEvent ev;
        XNextEvent(d, &ev);
        switch (ev.type) {
        case MotionNotify: {
            while (XCheckTypedEvent(d, MotionNotify, &ev))
                ;                       /* only the latest place counts */
            if (dropped)
                break;
            int rx = ev.xmotion.x_root, ry = ev.xmotion.y_root, ver = 0;
            last_state = ev.xmotion.state;
            last_rx = rx, last_ry = ry;
            Window t = target_at(d, app->root, None, rx, ry, &ver);
            if (t != target) {
                if (target)
                    tell(d, target, src, LEAVE, 0, 0, 0, 0);
                target = t, version = ver, accepted = 0;
                if (target)
                    tell(d, target, src, ENTER, (long) ((version < 5 ? version : 5) << 24), (long) URILIST, 0, 0);
            }
            if (target)
                tell(d, target, src, POSITION, 0, (long) rx << 16 | ry, (long) ev.xmotion.time,
                     (long) action_of(last_state));
            break;
        }
        case ButtonRelease:
            if (dropped)
                break;
            if (target && accepted) {
                tell(d, target, src, DROP, 0, (long) ev.xbutton.time, 0, 0);
                dropped = 1;
                gettimeofday(&until, NULL);
                until.tv_sec += 5;
            } else {
                if (target)
                    tell(d, target, src, LEAVE, 0, 0, 0, 0);
                done = 1;
            }
            XUngrabPointer(d, CurrentTime);
            XUngrabKeyboard(d, CurrentTime);
            break;
        case KeyPress:
            if (XLookupKeysym(&ev.xkey, 0) == XK_Escape && !dropped) {
                if (target)
                    tell(d, target, src, LEAVE, 0, 0, 0, 0);
                done = 1;
            }
            break;
        case SelectionRequest:
            if (ev.xselectionrequest.selection == SELECTION) {
                XSelectionRequestEvent *rq = &ev.xselectionrequest;
                XSelectionEvent re = { .type = SelectionNotify, .display = d, .requestor = rq->requestor,
                                       .selection = rq->selection, .target = rq->target, .time = rq->time,
                                       .property = None };
                Atom prop = rq->property ? rq->property : rq->target;
                if (rq->target == URILIST) {
                    XChangeProperty(d, rq->requestor, prop, URILIST, 8, PropModeReplace, (unsigned char *) list,
                                    (int) len);
                    re.property = prop;
                } else if (rq->target == TARGETS) {
                    Atom t[2] = { TARGETS, URILIST };
                    XChangeProperty(d, rq->requestor, prop, XA_ATOM, 32, PropModeReplace, (unsigned char *) t, 2);
                    re.property = prop;
                }
                XSendEvent(d, rq->requestor, False, NoEventMask, (XEvent *) &re);
                XFlush(d);
                break;
            }
            goto ours;
        case ClientMessage:
            if (ev.xclient.window == src && ev.xclient.message_type == STATUS &&
                (Window) ev.xclient.data.l[0] == target) {
                accepted = ev.xclient.data.l[1] & 1;
                break;
            }
            if (ev.xclient.window == src && ev.xclient.message_type == FINISHED) {
                took = version < 5 || (ev.xclient.data.l[1] & 1);
                done = 1;
                break;
            }
            /* a message for one of our windows (our own drop side too) */
            __attribute__((fallthrough));
        default:
        ours:
            for (int i = 0; i < app->n_windows; i++)
                if (app->windows[i]->win == ev.xany.window) {
                    sx_window_event(app->windows[i], &ev);
                    break;
                }
            break;
        }
    }
    XUngrabPointer(d, CurrentTime);
    XUngrabKeyboard(d, CurrentTime);
    XFreeCursor(d, hand);
    XFlush(d);
    free(list);
    return took;
}
