/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A picture from pixels, drawn at any size.
 *
 * Whoever has the pixels (a tray icon that came over D-Bus, later an icon from a theme or a
 * wallpaper read from a file) hands them over as 0xAARRGGBB, one 32-bit number per pixel, rows
 * top to bottom; the picture keeps them on the X server as a 32-bit pixmap, premultiplied the way
 * XRender wants. Drawing scales it smoothly (bilinear; a box filter would be finer for big
 * shrinks, later) and keeps its shape: it fits inside the box, centred. sx_image_cover fills the
 * box instead (a wallpaper): it keeps its shape too, and what sticks out is cut off evenly. */
#include "slynx.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/vfs.h>

SxImage *sx_image_new(SxApp *app, const uint32_t *argb, int w, int h)
{
    if (!argb || w < 1 || h < 1 || w > 8192 || h > 8192)
        return NULL;
    Display *d = app->dpy;
    XRenderPictFormat *f = XRenderFindStandardFormat(d, PictStandardARGB32);
    if (!f)
        return NULL;
    uint32_t *px = malloc((size_t) w * (size_t) h * 4);
    if (!px)
        return NULL;
    for (size_t i = 0; i < (size_t) w * (size_t) h; i++) {   /* premultiply: colour × its opacity */
        uint32_t p = argb[i], a = p >> 24;
        uint32_t r = ((p >> 16) & 0xff) * a / 255, g = ((p >> 8) & 0xff) * a / 255, b = (p & 0xff) * a / 255;
        px[i] = a << 24 | r << 16 | g << 8 | b;
    }
    SxImage *im = calloc(1, sizeof *im);
    im->w = w, im->h = h;
    im->pix = XCreatePixmap(d, app->root, (unsigned) w, (unsigned) h, 32);
    XImage *xi = XCreateImage(d, DefaultVisual(d, app->screen), 32, ZPixmap, 0, (char *) px, (unsigned) w,
                              (unsigned) h, 32, w * 4);
    if (!xi) {                          /* X couldn't make it (no memory): no picture, no crash */
        free(px);
        XFreePixmap(d, im->pix);
        free(im);
        return NULL;
    }
    GC gc = XCreateGC(d, im->pix, 0, NULL);
    XPutImage(d, im->pix, gc, xi, 0, 0, 0, 0, (unsigned) w, (unsigned) h);
    XFreeGC(d, gc);
    XDestroyImage(xi);                  /* frees px too */
    im->pic = XRenderCreatePicture(d, im->pix, f, 0, NULL);
    XRenderSetPictureFilter(d, im->pic, FilterBilinear, NULL, 0);
    im->dpy = d;
    return im;
}

void sx_image_draw(SxCanvas *c, SxImage *im, int x, int y, int w, int h)
{
    if (!im || w < 1 || h < 1)
        return;
    double s = (double) w / im->w < (double) h / im->h ? (double) w / im->w : (double) h / im->h;
    int tw = (int) (im->w * s + 0.5), th = (int) (im->h * s + 0.5);
    XTransform t = { { { XDoubleToFixed(1 / s), 0, 0 }, { 0, XDoubleToFixed(1 / s), 0 }, { 0, 0, XDoubleToFixed(1) } } };
    XRenderSetPictureTransform(im->dpy, im->pic, &t);
    XRenderComposite(im->dpy, PictOpOver, im->pic, None, c->pic, 0, 0, 0, 0, x + (w - tw) / 2, y + (h - th) / 2,
                     (unsigned) tw, (unsigned) th);
}

/* the same, see-through: percent 0 … 100 of its strength (a quiet icon until the mouse comes) */
void sx_image_draw_faded(SxCanvas *c, SxImage *im, int x, int y, int w, int h, int percent)
{
    if (!im || w < 1 || h < 1)
        return;
    if (percent >= 100) {
        sx_image_draw(c, im, x, y, w, h);
        return;
    }
    double s = (double) w / im->w < (double) h / im->h ? (double) w / im->w : (double) h / im->h;
    int tw = (int) (im->w * s + 0.5), th = (int) (im->h * s + 0.5);
    XTransform t = { { { XDoubleToFixed(1 / s), 0, 0 }, { 0, XDoubleToFixed(1 / s), 0 }, { 0, 0, XDoubleToFixed(1) } } };
    XRenderSetPictureTransform(im->dpy, im->pic, &t);
    XRenderColor alpha = { 0, 0, 0, (unsigned short) (0xffff * (percent < 0 ? 0 : percent) / 100) };
    Picture mask = XRenderCreateSolidFill(im->dpy, &alpha);
    XRenderComposite(im->dpy, PictOpOver, im->pic, mask, c->pic, 0, 0, 0, 0, x + (w - tw) / 2, y + (h - th) / 2,
                     (unsigned) tw, (unsigned) th);
    XRenderFreePicture(im->dpy, mask);
}

void sx_image_free(SxImage *im)
{
    if (!im)
        return;
    XRenderFreePicture(im->dpy, im->pic);
    XFreePixmap(im->dpy, im->pix);
    free(im);
}

/* the box filled, the shape kept, the overhang cut off evenly; percent 0 … 100 of its strength */
void sx_image_cover(SxImage *im, Picture dst, int x, int y, int w, int h, int percent)
{
    if (!im || w < 1 || h < 1 || percent <= 0)
        return;
    double s = (double) w / im->w > (double) h / im->h ? (double) w / im->w : (double) h / im->h;
    int ox = (int) ((im->w * s - w) / 2), oy = (int) ((im->h * s - h) / 2);
    XTransform t = { { { XDoubleToFixed(1 / s), 0, 0 }, { 0, XDoubleToFixed(1 / s), 0 }, { 0, 0, XDoubleToFixed(1) } } };
    XRenderSetPictureTransform(im->dpy, im->pic, &t);
    Picture mask = None;
    if (percent < 100) {
        XRenderColor alpha = { 0, 0, 0, (unsigned short) (0xffff * percent / 100) };
        mask = XRenderCreateSolidFill(im->dpy, &alpha);
    }
    XRenderComposite(im->dpy, PictOpOver, im->pic, mask, dst, ox, oy, 0, 0, x, y, (unsigned) w, (unsigned) h);
    if (mask)
        XRenderFreePicture(im->dpy, mask);
}

/* on a network disk (NFS, SMB, FUSE: sshfs, slynx-mount's places)? A wallpaper may not be: when the
 * server goes, reading it would make the window manager wait */
int sx_path_on_network(const char *path)
{
    struct statfs fs;
    if (!path || statfs(path, &fs) != 0)
        return 0;
    switch ((unsigned long) fs.f_type) {
    case 0x6969UL:                      /* NFS */
    case 0x517BUL:                      /* SMB */
    case 0xFF534D42UL:                  /* CIFS */
    case 0xFE534D42UL:                  /* SMB2 */
    case 0x65735546UL:                  /* FUSE */
    case 0x73757245UL:                  /* Coda */
    case 0x5346414FUL:                  /* AFS */
        return 1;
    }
    return 0;
}

/* a picture read to fill a box of w × h (a wallpaper): only the kinds we read ourselves (PNG, JPEG,
 * WebP, SVG; never a helper program), a plain file, shrunk to what the box needs (a box filter:
 * fine even from a 50-megapixel photo); NULL: no such file, not a picture, or no memory */
SxImage *sx_image_load_cover(SxApp *app, const char *path, int w, int h)
{
    struct stat st;
    if (!path || !*path || w < 1 || h < 1 || !sx_pic_is_picture(path) ||
        stat(path, &st) != 0 || !S_ISREG(st.st_mode) || sx_path_on_network(path))
        return NULL;
    int box = 2 * (w > h ? w : h), W = 0, H = 0;
    if (box > 8192)
        box = 8192;
    uint32_t *px = sx_pic_pixels(path, box, &W, &H);
    if (!px || W < 1 || H < 1) {
        free(px);
        return NULL;
    }
    double s = (double) w / W > (double) h / H ? (double) w / W : (double) h / H;
    if (s < 1)                          /* bigger than needed: down to the size it's shown at */
        px = sx_pic_fit(px, &W, &H, (int) ceil((W > H ? W : H) * s));
    px = sx_pic_fit(px, &W, &H, 8192);
    SxImage *im = sx_image_new(app, px, W, H);
    free(px);
    return im;
}
