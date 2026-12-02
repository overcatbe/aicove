/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Another program's window, small, in our own canvas: its picture as the compositor keeps it
 * (Composite: every window on a composited desktop draws into a hidden pixmap, and any program
 * may name that pixmap), scaled smoothly with XRender. For slynxcontrol's thumbnails, an Alt+Tab
 * with pictures, anything that shows windows. A window that isn't on the screen (minimised) has
 * no picture: then nothing is drawn and 0 comes back. */
#include "slynx.h"
#include <X11/extensions/Xcomposite.h>

static int FAILED;
static int trap(Display *d, XErrorEvent *e)
{
    (void) d; (void) e;
    FAILED = 1;
    return 0;
}

/* the window as the desktop has it: a program's window sits in a frame the window manager made */
static Window top_level(Display *d, Window w)
{
    Window root = DefaultRootWindow(d), parent = w, r, *kids = NULL;
    unsigned n;
    while (w && w != root) {
        if (!XQueryTree(d, w, &r, &parent, &kids, &n))
            return None;
        if (kids)
            XFree(kids);
        if (parent == root)
            return w;
        w = parent;
    }
    return None;
}

int sx_draw_window(SxCanvas *c, Window target, int x, int y, int w, int h)
{
    Display *d = c->app->dpy;
    Window top = top_level(d, target);
    XWindowAttributes wa;
    if (!top || !XGetWindowAttributes(d, top, &wa) || wa.map_state != IsViewable || wa.width < 1 || wa.height < 1)
        return 0;
    int (*old)(Display *, XErrorEvent *) = XSetErrorHandler(trap);
    FAILED = 0;
    Pixmap pix = XCompositeNameWindowPixmap(d, top);
    XSync(d, False);
    if (FAILED) {                           /* nobody composites: there is no picture to borrow */
        XSetErrorHandler(old);
        return 0;
    }
    XRenderPictFormat *f = XRenderFindVisualFormat(d, wa.visual);
    Picture src = XRenderCreatePicture(d, pix, f, 0, NULL);
    /* fit inside w × h, keep its shape, centred */
    int fw = wa.width + 2 * wa.border_width, fh = wa.height + 2 * wa.border_width;
    double s = (double) w / fw < (double) h / fh ? (double) w / fw : (double) h / fh;
    int tw = (int) (fw * s), th = (int) (fh * s);
    XTransform t = { { { XDoubleToFixed(1 / s), 0, 0 }, { 0, XDoubleToFixed(1 / s), 0 }, { 0, 0, XDoubleToFixed(1) } } };
    XRenderSetPictureTransform(d, src, &t);
    XRenderSetPictureFilter(d, src, FilterBilinear, NULL, 0);
    XRenderComposite(d, f && f->direct.alphaMask ? PictOpOver : PictOpSrc, src, None, c->pic, 0, 0, 0, 0,
                     x + (w - tw) / 2, y + (h - th) / 2, (unsigned) tw, (unsigned) th);
    XRenderFreePicture(d, src);
    XFreePixmap(d, pix);
    XSync(d, False);
    XSetErrorHandler(old);
    return !FAILED;
}
