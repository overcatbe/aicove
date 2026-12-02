/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Touch: is the event being handled from a finger or from the mouse?
 *
 * The X server turns a finger into a pretend mouse (one finger = the left button), and slynx keeps
 * taking those normal events exactly as before: nothing here changes how events arrive. Besides
 * them, slynx listens to XInput2's raw touch events on the root window: they say a finger went
 * down, moved or came up, anywhere on the screen. A pointer event that comes while a finger is
 * down, or within a moment of the last finger event (same server clock), came from that finger:
 * sx_finger() says so while it is handled. The mouse never sends raw touch events, so for the
 * mouse nothing changes.
 *
 * Without XInput2 2.2 (or without a touch screen) there are simply no raw touch events, and
 * sx_finger() is always 0.
 * SLYNX_TOUCH_DEBUG=1 prints each finger press and release, for testers with a touch screen.
 * SLYNX_TOUCH_FAKE=1 makes the mouse's left button count as a finger: to try touch without one;
 * the right button pressed while the left is held is a second finger (a two-finger tap). */
#include "slynx.h"
#include <X11/extensions/XInput2.h>
#include <stdio.h>
#include <stdlib.h>

void sx_window_event(SxWindow *w, XEvent *ev);      /* window.c */

static void two_finger(SxApp *app, int touches_before);   /* step 5, below */
#define FINGER_MS 120               /* a pointer event this close to a finger event is that finger's */

static int DEBUG, FAKE;

void sx_touch_init(SxApp *app)
{
    int ev, err;
    DEBUG = getenv("SLYNX_TOUCH_DEBUG") && *getenv("SLYNX_TOUCH_DEBUG") == '1';
    FAKE = getenv("SLYNX_TOUCH_FAKE") && *getenv("SLYNX_TOUCH_FAKE") == '1';
    if (!XQueryExtension(app->dpy, "XInputExtension", &app->xi_opcode, &ev, &err)) {
        app->xi_opcode = 0;
        return;
    }
    int major = 2, minor = 2;                   /* touch came with XInput 2.2 */
    if (XIQueryVersion(app->dpy, &major, &minor) != Success || major < 2 || (major == 2 && minor < 2)) {
        app->xi_opcode = 0;
        return;
    }
    unsigned char bits[XIMaskLen(XI_LASTEVENT)] = { 0 };
    XISetMask(bits, XI_RawTouchBegin);
    XISetMask(bits, XI_RawTouchUpdate);
    XISetMask(bits, XI_RawTouchEnd);
    XIEventMask mask = { XIAllMasterDevices, sizeof bits, bits };
    XISelectEvents(app->dpy, app->root, &mask, 1);
}

/* a raw touch event: count the fingers, remember when; 1 = it was one (nothing else to do with it) */
int sx_touch_event(SxApp *app, XEvent *ev)
{
    if (!app->xi_opcode || ev->type != GenericEvent || ev->xcookie.extension != app->xi_opcode)
        return 0;
    if (!XGetEventData(app->dpy, &ev->xcookie))
        return 1;
    XIRawEvent *raw = ev->xcookie.data;
    int before = app->touches;
    switch (ev->xcookie.evtype) {
    case XI_RawTouchBegin:
        app->touches++;
        break;
    case XI_RawTouchEnd:
        if (app->touches > 0)
            app->touches--;
        break;
    default:
        break;
    }
    app->touch_last = raw->time;
    XFreeEventData(app->dpy, &ev->xcookie);
    two_finger(app, before);
    return 1;
}

/* before a pointer event is handled: did a finger send it? 1: it was only the fake second
 * finger (SLYNX_TOUCH_FAKE), nothing more to do with it */
int sx_touch_mark(SxApp *app, XEvent *ev)
{
    Time t;
    switch (ev->type) {
    case ButtonPress:
    case ButtonRelease:
        t = ev->xbutton.time;
        break;
    case MotionNotify:
        t = ev->xmotion.time;
        break;
    default:
        app->finger = 0;
        return 0;
    }
    long d = (long) (t - app->touch_last);      /* the server's clock in ms; it wraps, so as a difference */
    app->finger = app->xi_opcode && app->touch_last && (app->touches > 0 || (d >= -FINGER_MS && d <= FINGER_MS));
    if (FAKE) {                                 /* the left button is a finger, and it is down while held */
        if (ev->type != MotionNotify && ev->xbutton.button == Button3 && (ev->xbutton.state & Button1Mask)) {
            int before = app->touches;          /* the right one meanwhile: a second finger */
            app->touches = ev->type == ButtonPress ? 2 : 1;
            app->touch_last = t;
            app->finger = 1;
            two_finger(app, before);
            return 1;
        }
        int left = ev->type == MotionNotify ? !!(ev->xmotion.state & Button1Mask) : ev->xbutton.button == Button1;
        int before = app->touches;
        app->finger = left;
        if (left)
            app->touch_last = t;
        app->touches = left && ev->type != ButtonRelease ? (before > 1 ? before : 1) : (left ? 0 : before);
        if (before && !app->touches)
            two_finger(app, before);
    }
    if (DEBUG && app->finger && ev->type != MotionNotify)
        fprintf(stderr, "slynx touch: finger %s at %d,%d\n", ev->type == ButtonPress ? "press" : "release",
                ev->xbutton.x, ev->xbutton.y);
    return 0;
}

int sx_finger(SxApp *app)
{
    return app->finger;
}

/* ---- Touch steps 2 and 3: long-press, tap, swipe (finger only) ---------------------------------
 * Two kinds of place:
 * - Something a swipe scrolls (a list, text, millerSX's columns, a page that scrolls; its class
 *   says .swipe): the finger's press is held back (T_PEND) until it is clear what it is:
 *     lifted before moving or the long-press time: a tap: the press and the lift go through as
 *       they came, so a tap is a click;
 *     moved a few px: a swipe (T_SWIPE): it scrolls the way the wheel does, as wheel steps where the
 *       finger started, so whatever scrolls with the wheel scrolls; up/down, or sideways when the
 *       finger went sideways (millerSX's columns); after the lift it glides on and slows down;
 *       nothing was pressed, so nothing got selected on the way;
 *     held still for touch → longpress ms (default 500): held (T_HELD): the press goes on now, so
 *       what is under the finger lights up (you see the hold took); moving drags it (a file, like on
 *       a phone); lifting calls the press off and gives a right-click (its menu).
 * - Anything else (a slider, a colour square, a picture you pan, a scroll bar, a button outside a
 *   page): the press goes through at once, as with the mouse; held still that long it becomes a
 *   right-click there and then (T_ARMED), and the lift after it is eaten once, so the menu it
 *   opened chooses nothing.
 * The mouse never goes through any of this. */
enum { T_NONE, T_ARMED, T_PEND, T_HELD, T_SWIPE, T_TWO };

static void lp_fire(SxApp *app, void *data);

static SxWindow *lp_window(SxApp *app)
{
    for (int i = 0; i < app->n_windows; i++)
        if (app->windows[i]->win == app->lp_win && !app->windows[i]->closing)
            return app->windows[i];
    return NULL;
}

static void stop_timers(SxApp *app)
{
    if (app->lp_id)
        sx_after_cancel(app, app->lp_id);
    if (app->sw_glide)
        sx_after_cancel(app, app->sw_glide);
    app->lp_id = app->sw_glide = 0;
}

static void start(SxWindow *w, XButtonEvent *e, int mode)
{
    SxApp *app = w->app;
    stop_timers(app);
    app->tmode = mode;
    app->lp_win = w->win;
    app->lp_ev = *e;
    app->lp_id = sx_after(app, sx_setting_int("touch", "longpress", 500, 200, 2000), lp_fire, NULL);
}

void sx_touch_arm(SxWindow *w, XButtonEvent *e)
{
    if (w->app->replay || !w->app->finger || e->button != Button1 || w->popup)
        return;                         /* only a finger's own press (not one touch.c handed on) */
    start(w, e, T_ARMED);
}

void sx_touch_hold(SxWindow *w, XButtonEvent *e)
{
    start(w, e, T_PEND);
}

/* an event through the window as if X had sent it, past the holding back */
static void replay(SxWindow *w, XEvent *ev)
{
    SxApp *app = w->app;
    app->replay = 1;
    sx_window_event(w, ev);
    app->replay = 0;
}

static void press_now(SxWindow *w, int button, unsigned state)
{
    XEvent e = { 0 };
    e.xbutton = w->app->lp_ev;
    e.xbutton.type = ButtonPress;
    e.xbutton.button = (unsigned) button;
    e.xbutton.state = state;
    replay(w, &e);
}

/* a right-click where the finger was: a press and a release, as the mouse sends them */
static void right_click(SxApp *app, SxWindow *w)
{
    unsigned state = app->lp_ev.state & ~(unsigned) Button1Mask;
    press_now(w, Button3, state);
    if (!(w = lp_window(app)))          /* the press may have closed the window */
        return;
    XEvent e = { 0 };
    e.xbutton = app->lp_ev;
    e.xbutton.type = ButtonRelease;
    e.xbutton.button = Button3;
    e.xbutton.state = state | Button3Mask;
    replay(w, &e);
    if (DEBUG)
        fprintf(stderr, "slynx touch: long-press at %d,%d = right-click\n", app->lp_ev.x, app->lp_ev.y);
}

/* call off a press a widget has: released outside, so it chooses nothing */
static void cancel_left(SxWindow *w)
{
    if (w->grab) {
        SxWidget *wd = w->grab;
        w->grab = NULL;
        wd->pressed = 0;
        if (wd->cls->release)
            wd->cls->release(wd, -wd->w - 1, -wd->h - 1, 0);
        w->dirty = 1;
    }
    w->bar_drag = NULL;
}

static void lp_fire(SxApp *app, void *data)
{
    (void) data;
    app->lp_id = 0;
    SxWindow *w = lp_window(app);
    if (!app->touches || !w) {          /* the finger is gone, its lift just not here yet */
        app->tmode = T_NONE;
        return;
    }
    if (app->tmode == T_PEND) {         /* held: it lights up; a move drags, a lift gives the menu */
        app->tmode = T_HELD;
        press_now(w, Button1, app->lp_ev.state);
        if (DEBUG)
            fprintf(stderr, "slynx touch: held at %d,%d\n", app->lp_ev.x, app->lp_ev.y);
        return;
    }
    if (app->tmode != T_ARMED)
        return;
    cancel_left(w);                     /* the left press: released outside */
    app->tmode = T_NONE;
    right_click(app, w);
    app->lp_swallow = 1;
}

/* the swipe's wheel steps: one per so many px, where the finger started */
static void swipe_steps(SxApp *app)
{
    SxWindow *w = lp_window(app);
    if (!w)
        return;
    int step = 3 * sx_control_height(app);      /* what one wheel step scrolls a page */
    while (app->sw_acc >= step || app->sw_acc <= -step) {
        int fwd = app->sw_acc > 0;              /* the finger went up/left: the content follows it */
        app->sw_acc += fwd ? -step : step;
        int b = app->sw_axis ? (fwd ? 7 : 6) : (fwd ? Button5 : Button4);
        press_now(w, b, 0);
        if (!(w = lp_window(app)))
            return;
    }
}

static void glide(SxApp *app, void *data)
{
    (void) data;
    app->sw_glide = 0;
    if (!lp_window(app) || (app->sw_vel < 0.05 && app->sw_vel > -0.05))
        return;
    app->sw_acc += app->sw_vel * 16;
    app->sw_vel *= 0.94;
    swipe_steps(app);
    app->sw_glide = sx_after(app, 16, glide, NULL);
}

int sx_touch_motion(SxWindow *w, XMotionEvent *e)
{
    SxApp *app = w->app;
    if (app->replay || !app->finger || app->tmode == T_NONE)
        return 0;
    int dx = e->x_root - app->lp_ev.x_root, dy = e->y_root - app->lp_ev.y_root, far = sx_px(app, 12);
    int moved = dx * dx + dy * dy > far * far;
    switch (app->tmode) {
    case T_ARMED:                       /* moved: a drag or the widget's own business, no menu */
        if (moved) {
            stop_timers(app);
            app->tmode = T_NONE;
        }
        return 0;
    case T_TWO:                         /* two fingers that move: no tap (nothing else yet) */
        if (moved)
            app->tmode = T_NONE;
        return 1;
    case T_HELD:                        /* held, then moved: the press it has drags */
        if (!moved)
            return 1;
        stop_timers(app);
        app->tmode = T_NONE;
        return 0;                       /* this move goes on to it */
    case T_PEND:
        if (!moved)
            return 1;
        stop_timers(app);
        app->tmode = T_SWIPE;
        app->sw_axis = dx * dx > dy * dy;
        app->sw_acc = 0;
        app->sw_vel = 0;
        app->sw_last = app->sw_axis ? app->lp_ev.x_root : app->lp_ev.y_root;
        app->sw_last_t = app->lp_ev.time;
        /* this move already scrolls */
        /* fall through */
    case T_SWIPE: {
        int pos = app->sw_axis ? e->x_root : e->y_root;
        double d = app->sw_last - pos;  /* up/left is forward */
        long dt = (long) (e->time - app->sw_last_t);
        if (dt > 0)
            app->sw_vel = 0.6 * app->sw_vel + 0.4 * d / (double) dt;
        app->sw_acc += d;
        app->sw_last = pos;
        app->sw_last_t = e->time;
        swipe_steps(app);
        return 1;
    }
    default:
        return 0;
    }
}

int sx_touch_released(SxWindow *w, XButtonEvent *e)
{
    SxApp *app = w->app;
    if (app->replay || e->button != Button1)
        return 0;
    if (app->lp_swallow) {
        app->lp_swallow = 0;
        return 1;
    }
    if (app->tmode == T_TWO) {          /* the first finger up, the second still down: wait for it */
        app->two_lifted = 1;
        return 1;
    }
    int mode = app->tmode;
    stop_timers(app);
    app->tmode = T_NONE;
    switch (mode) {
    case T_PEND:                        /* a tap: the press now, then this lift as it came */
        press_now(w, Button1, app->lp_ev.state);
        return 0;
    case T_HELD:                        /* held and lifted: the press called off, its menu */
        cancel_left(w);
        right_click(app, w);
        return 1;
    case T_SWIPE:                       /* let go: it glides on, slowing down */
        if (e->time - app->sw_last_t > 80)
            app->sw_vel = 0;            /* it had stopped before the lift */
        if (app->sw_vel > 0.05 || app->sw_vel < -0.05)
            app->sw_glide = sx_after(app, 16, glide, NULL);
        return 1;
    default:
        return 0;
    }
}

/* ---- Touch step 5: two-finger tap = middle-click ------------------------------------------------
 * The X server makes only the first finger a pretend mouse; a second one shows only in the raw
 * touch events. A second finger coming down shortly after the first (while the first is still
 * waiting to be a tap, a swipe or a hold), and both lifting soon without the first moving, is a
 * middle-click where the first finger was: "open in a new window" and the like. Whatever the first
 * finger had started is called off; its lift is eaten. Off in slynxsys → Touch (touch → twofinger). */
#define TWO_MS 300                      /* the second finger within this of the first */
#define TWO_TAP_MS 600                  /* both up within this of the first */

static void two_finger(SxApp *app, int before)
{
    SxWindow *w = lp_window(app);
    if (app->touches == 2 && before == 1) {             /* a second finger came down */
        long d = (long) (app->touch_last - app->lp_ev.time);
        if (!w || (app->tmode != T_PEND && app->tmode != T_ARMED) || d < 0 || d > TWO_MS ||
            !sx_setting_bool("touch", "twofinger", 1))
            return;
        if (app->tmode == T_ARMED)
            cancel_left(w);                             /* its press went through: call it off */
        stop_timers(app);
        app->tmode = T_TWO;
        app->two_lifted = 0;
        return;
    }
    if (app->touches || app->tmode != T_TWO)
        return;
    /* the last finger came up: a tap if it was quick */
    app->tmode = T_NONE;
    long d = (long) (app->touch_last - app->lp_ev.time);
    if (!w || d < 0 || d > TWO_TAP_MS)
        return;
    press_now(w, Button2, app->lp_ev.state & ~(unsigned) Button1Mask);
    if ((w = lp_window(app))) {
        XEvent e = { 0 };
        e.xbutton = app->lp_ev;
        e.xbutton.type = ButtonRelease;
        e.xbutton.button = Button2;
        e.xbutton.state = (app->lp_ev.state & ~(unsigned) Button1Mask) | Button2Mask;
        replay(w, &e);
    }
    app->lp_swallow = !app->two_lifted;                 /* the first finger's lift is still to come */
    if (DEBUG)
        fprintf(stderr, "slynx touch: two-finger tap at %d,%d = middle-click\n", app->lp_ev.x, app->lp_ev.y);
}
