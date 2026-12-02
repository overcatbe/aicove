/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The clipboard: a program puts text there (Copy), others ask for it (Paste).
 *
 * X has no clipboard store: the program that copied "owns" the CLIPBOARD selection and hands the
 * text to whoever asks (a SelectionRequest), as UTF-8 or plain text; when another program
 * copies, X tells us we lost it (SelectionClear). A small window of our own, never shown, is the
 * owner. A password can be put there for a while only: after that, if it's still ours, it goes
 * (and its copy here is wiped).
 *
 * The text lives as long as the program does: close it, and what it copied is gone too (as in
 * every X program without a clipboard manager; slynxclip keeps it). A copy that goes after a while
 * is a secret (a password): it says so (x-kde-passwordManagerHint = secret, as KeePassXC does), and
 * clipboard keepers like slynxclip leave it alone.
 *
 * Paste (sx_clip_get): we ask the owner for UTF-8 text (ConvertSelection), it puts it on our small
 * window and tells us (SelectionNotify); the text goes to the callback, NULL when there is none or
 * the owner doesn't answer within two seconds. Our own copy is handed over at once. Very big texts
 * sent in pieces (INCR) aren't taken: NULL.
 *
 * Files (sx_clip_set_files): offered as x-special/gnome-copied-files ("copy" or "cut", then a
 * file:// URI per line: what Thunar, Nautilus, GTK's dialogs and millerX speak), text/uri-list,
 * and as text (the paths, for a terminal). sx_clip_get_files asks for the first, and hands over
 * the paths decoded.
 *
 * A picture (sx_clip_set_image): offered as image/png (what GIMP, browsers and office programs
 * take; a JPEG is made into a PNG for it), as its own JPEG too when it is one, and its path as text.
 *
 * The selection (PRIMARY), the X way: what you select is offered to the others at once, and a
 * middle click pastes it. A widget with a selection claims it (sx_primary_claim, with a function
 * that gives its selected text); the text is only taken when someone asks, so a long drag costs
 * nothing. Another program selecting something takes it over; the widget going away (its destroy:
 * sx_primary_release) gives it up. A password field never claims it. sx_primary_get is Paste for
 * it: ours at once, another program's the usual way. */
#include "slynx.h"
#include <X11/Xatom.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static Atom CLIPBOARD, UTF8, TARGETS, TEXT, PASTE, INCR, GNOME_FILES, URI_LIST, SECRET, PNG, JPEG, HTML;
static char *CLIP_HTML;             /* copied as a web page too (sx_clip_set_html; NULL: text only) */
static unsigned char *IMG_PNG, *IMG_JPEG;    /* a copied picture: as PNG, and its own JPEG (NULL: none) */
static size_t IMG_PNG_LEN, IMG_JPEG_LEN;
static Atom PASTE_TARGET;           /* what the paste asked for */
static Atom PASTE_SEL;              /* and from which selection: CLIPBOARD or PRIMARY */
static SxWidget *PRIMARY_W;         /* the widget whose selection is PRIMARY now (NULL: none of ours) */
static char *(*PRIMARY_TEXT)(SxWidget *w);   /* its selected text, malloc'd (NULL: nothing) */
static void (*PASTE_CB)(const char *text, void *data);
static void *PASTE_DATA;
static int PASTE_TIMER;

static void atoms(SxApp *a)
{
    if (CLIPBOARD)
        return;
    CLIPBOARD = XInternAtom(a->dpy, "CLIPBOARD", False);
    UTF8 = XInternAtom(a->dpy, "UTF8_STRING", False);
    TARGETS = XInternAtom(a->dpy, "TARGETS", False);
    TEXT = XInternAtom(a->dpy, "TEXT", False);
    PASTE = XInternAtom(a->dpy, "SX_PASTE", False);
    INCR = XInternAtom(a->dpy, "INCR", False);
    GNOME_FILES = XInternAtom(a->dpy, "x-special/gnome-copied-files", False);
    URI_LIST = XInternAtom(a->dpy, "text/uri-list", False);
    SECRET = XInternAtom(a->dpy, "x-kde-passwordManagerHint", False);
    PNG = XInternAtom(a->dpy, "image/png", False);
    JPEG = XInternAtom(a->dpy, "image/jpeg", False);
    HTML = XInternAtom(a->dpy, "text/html", False);
}

static void paste_done(SxApp *a, const char *text)
{
    void (*cb)(const char *, void *) = PASTE_CB;
    void *data = PASTE_DATA;
    PASTE_CB = NULL;
    if (PASTE_TIMER) {
        sx_after_cancel(a, PASTE_TIMER);
        PASTE_TIMER = 0;
    }
    if (cb)
        cb(text, data);
}

static void paste_timeout(SxApp *a, void *data)
{
    (void) data;
    PASTE_TIMER = 0;
    paste_done(a, NULL);            /* the owner didn't answer */
}

void sx_clip_get(SxApp *a, void (*cb)(const char *text, void *data), void *data)
{
    atoms(a);
    if (!a->clip_win)
        a->clip_win = XCreateSimpleWindow(a->dpy, a->root, -10, -10, 1, 1, 0, 0, 0);
    if (a->clip_text && XGetSelectionOwner(a->dpy, CLIPBOARD) == a->clip_win) {
        cb(a->clip_text, data);         /* our own copy */
        return;
    }
    if (XGetSelectionOwner(a->dpy, CLIPBOARD) == None) {
        cb(NULL, data);
        return;
    }
    if (PASTE_CB)
        paste_done(a, NULL);            /* an older ask that never got its answer */
    PASTE_CB = cb;
    PASTE_DATA = data;
    PASTE_TARGET = UTF8;
    PASTE_SEL = CLIPBOARD;
    XConvertSelection(a->dpy, CLIPBOARD, UTF8, PASTE, a->clip_win, CurrentTime);
    PASTE_TIMER = sx_after(a, 2000, paste_timeout, NULL);
    XFlush(a->dpy);
}

static void forget(SxApp *a)
{
    free(a->clip_files);
    a->clip_files = NULL;
    free(IMG_PNG);
    free(IMG_JPEG);
    IMG_PNG = IMG_JPEG = NULL;
    free(CLIP_HTML);
    CLIP_HTML = NULL;
    IMG_PNG_LEN = IMG_JPEG_LEN = 0;
    if (a->clip_text) {
        explicit_bzero(a->clip_text, strlen(a->clip_text));
        free(a->clip_text);
        a->clip_text = NULL;
    }
    if (a->clip_timer) {
        sx_after_cancel(a, a->clip_timer);
        a->clip_timer = 0;
    }
}

static void expired(SxApp *a, void *data)
{
    (void) data;
    a->clip_timer = 0;
    if (a->clip_win && XGetSelectionOwner(a->dpy, CLIPBOARD) == a->clip_win)
        XSetSelectionOwner(a->dpy, CLIPBOARD, None, CurrentTime);
    forget(a);
    XFlush(a->dpy);
}

void sx_clip_set(SxApp *a, const char *text, int clear_ms)
{
    atoms(a);
    forget(a);
    if (!a->clip_win)
        a->clip_win = XCreateSimpleWindow(a->dpy, a->root, -10, -10, 1, 1, 0, 0, 0);
    a->clip_text = strdup(text ? text : "");
    XSetSelectionOwner(a->dpy, CLIPBOARD, a->clip_win, CurrentTime);
    if (clear_ms > 0)
        a->clip_timer = sx_after(a, clear_ms, expired, NULL);
    XFlush(a->dpy);
}

/* formatted text: a program that takes HTML gets html, the others text */
void sx_clip_set_html(SxApp *a, const char *html, const char *text)
{
    sx_clip_set(a, text ? text : html, 0);
    CLIP_HTML = strdup(html ? html : "");
}

/* ---- a picture ---- */
static unsigned char *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rbe");
    if (!f)
        return NULL;
    unsigned char *buf = NULL;
    size_t n = 0, cap = 0, got;
    for (;;) {
        if (n == cap) {
            unsigned char *t = realloc(buf, cap = cap ? cap * 2 : 65536);
            if (!t) {
                free(buf);
                fclose(f);
                return NULL;
            }
            buf = t;
        }
        if (!(got = fread(buf + n, 1, cap - n, f)))
            break;
        n += got;
    }
    fclose(f);
    *len = n;
    return buf;
}

int sx_clip_set_image(SxApp *a, const char *path)
{
    size_t len = 0;
    unsigned char *own = read_file(path, &len);
    if (!own || len < 8) {
        free(own);
        return 0;
    }
    unsigned char *png = NULL, *jpeg = NULL;
    size_t png_len = 0, jpeg_len = 0;
    if (!memcmp(own, "\x89PNG", 4)) {
        png = own;
        png_len = len;
    } else {                        /* another kind (a JPEG …): a PNG made of it, the JPEG kept too */
        if (own[0] == 0xff && own[1] == 0xd8) {
            jpeg = own;
            jpeg_len = len;
        } else {
            free(own);
        }
        int w, h;
        uint32_t *px = sx_pic_pixels(path, 8192, &w, &h);
        char tmp[] = "/tmp/slynx-clip-XXXXXX";
        int fd = px ? mkstemp(tmp) : -1;
        if (fd >= 0) {
            close(fd);
            if (sx_pic_save_png(tmp, px, w, h, NULL, NULL, 0))
                png = read_file(tmp, &png_len);
            unlink(tmp);
        }
        free(px);
        if (!png && !jpeg)
            return 0;
    }
    sx_clip_set(a, path, 0);        /* the path as text (a terminal, a file manager) */
    IMG_PNG = png;
    IMG_PNG_LEN = png_len;
    IMG_JPEG = jpeg;
    IMG_JPEG_LEN = jpeg_len;
    return 1;
}

/* ---- files ---- */
static int unreserved(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("-._~/", c);
}

void sx_clip_set_files(SxApp *a, const char *const *paths, int n, int cut)
{
    size_t room = 16, troom = 1;
    for (int i = 0; i < n; i++)
        room += strlen(paths[i]) * 3 + 10, troom += strlen(paths[i]) + 1;
    char *files = malloc(room), *text = malloc(troom);
    if (!files || !text) {
        free(files);
        free(text);
        return;
    }
    char *o = files, *t = text;
    o += sprintf(o, "%s", cut ? "cut" : "copy");
    for (int i = 0; i < n; i++) {
        o += sprintf(o, "\nfile://");
        for (const unsigned char *p = (const unsigned char *) paths[i]; *p; p++)
            o += unreserved(*p) ? sprintf(o, "%c", *p) : sprintf(o, "%%%02X", *p);
        t += sprintf(t, "%s%s", i ? "\n" : "", paths[i]);
    }
    *t = 0;
    sx_clip_set(a, text, 0);
    free(text);
    a->clip_files = files;
}

/* "copy\nfile:///a%20b" → "copy\n/a b"; a line that isn't a local file is left out */
static char *decode_files(const char *in)
{
    char *out = malloc(strlen(in) + 8), *o = out;
    if (!out)
        return NULL;
    const char *nl = strchr(in, '\n');
    if (!nl) {
        free(out);
        return NULL;
    }
    int k = (int) (nl - in);
    if (k && in[k - 1] == '\r')
        k--;
    if (!((k == 4 && !strncmp(in, "copy", 4)) || (k == 3 && !strncmp(in, "cut", 3)))) {
        free(out);
        return NULL;
    }
    o += sprintf(o, "%.*s", k, in);
    int any = 0;
    for (const char *l = nl + 1; *l;) {
        const char *e = strchr(l, '\n');
        size_t len = e ? (size_t) (e - l) : strlen(l);
        if (len && l[len - 1] == '\r')
            len--;
        if (len > 7 && !strncmp(l, "file://", 7)) {
            const char *p = l + 7;
            if (*p != '/') {            /* file://host/path: the host's part skipped */
                p = memchr(p, '/', len - 7);
                if (!p)
                    goto next;
            }
            char *one = strndup(p, (size_t) (l + len - p));
            /* %00 would cut the path short, and a decoded line break would make one path two
             * (security review): such a URI isn't a path we hand on */
            if (one && !strstr(one, "%00")) {
                char *at = o;
                *o++ = '\n';
                sx_pct_decode(one, o, strlen(one) + 1);    /* never longer than it was */
                if (strpbrk(o, "\n\r")) {
                    o = at;
                    *o = 0;
                } else {
                    o += strlen(o);
                    any = 1;
                }
            }
            free(one);
        }
    next:
        if (!e)
            break;
        l = e + 1;
    }
    *o = 0;
    if (!any) {
        free(out);
        return NULL;
    }
    return out;
}

static void (*FILES_CB)(const char *files, void *data);
static void *FILES_DATA;

static void files_got(const char *text, void *data)
{
    (void) data;
    void (*cb)(const char *, void *) = FILES_CB;
    FILES_CB = NULL;
    char *f = text ? decode_files(text) : NULL;
    if (cb)
        cb(f, FILES_DATA);
    free(f);
}

void sx_clip_get_files(SxApp *a, void (*cb)(const char *files, void *data), void *data)
{
    atoms(a);
    if (!a->clip_win)
        a->clip_win = XCreateSimpleWindow(a->dpy, a->root, -10, -10, 1, 1, 0, 0, 0);
    if (a->clip_files && XGetSelectionOwner(a->dpy, CLIPBOARD) == a->clip_win) {
        char *f = decode_files(a->clip_files);      /* our own */
        cb(f, data);
        free(f);
        return;
    }
    if (XGetSelectionOwner(a->dpy, CLIPBOARD) == None) {
        cb(NULL, data);
        return;
    }
    if (PASTE_CB)
        paste_done(a, NULL);
    FILES_CB = cb;
    FILES_DATA = data;
    PASTE_CB = files_got;
    PASTE_DATA = NULL;
    PASTE_TARGET = GNOME_FILES;
    PASTE_SEL = CLIPBOARD;
    XConvertSelection(a->dpy, CLIPBOARD, GNOME_FILES, PASTE, a->clip_win, CurrentTime);
    PASTE_TIMER = sx_after(a, 2000, paste_timeout, NULL);
    XFlush(a->dpy);
}

/* ---- the selection (PRIMARY) ---- */
void sx_primary_claim(SxWidget *w, char *(*text)(SxWidget *w))
{
    SxApp *a = w->win->app;
    atoms(a);
    if (!a->clip_win)
        a->clip_win = XCreateSimpleWindow(a->dpy, a->root, -10, -10, 1, 1, 0, 0, 0);
    PRIMARY_TEXT = text;
    if (PRIMARY_W == w)
        return;                         /* ours already (a drag goes on): nothing to tell X */
    PRIMARY_W = w;
    XSetSelectionOwner(a->dpy, XA_PRIMARY, a->clip_win, CurrentTime);
    XFlush(a->dpy);
}

void sx_primary_release(SxWidget *w)
{
    if (PASTE_CB && PASTE_DATA == w)    /* a middle-click paste on its way to it: it goes nowhere */
        PASTE_CB = NULL;
    if (PRIMARY_W != w)
        return;
    SxApp *a = w->win->app;
    PRIMARY_W = NULL;
    PRIMARY_TEXT = NULL;
    if (a->clip_win && XGetSelectionOwner(a->dpy, XA_PRIMARY) == a->clip_win)
        XSetSelectionOwner(a->dpy, XA_PRIMARY, None, CurrentTime);
}

void sx_primary_get(SxApp *a, void (*cb)(const char *text, void *data), void *data)
{
    atoms(a);
    if (!a->clip_win)
        a->clip_win = XCreateSimpleWindow(a->dpy, a->root, -10, -10, 1, 1, 0, 0, 0);
    Window owner = XGetSelectionOwner(a->dpy, XA_PRIMARY);
    if (owner == a->clip_win) {         /* our own selection */
        char *t = PRIMARY_W && PRIMARY_TEXT ? PRIMARY_TEXT(PRIMARY_W) : NULL;
        cb(t, data);
        if (t) {
            explicit_bzero(t, strlen(t));
            free(t);
        }
        return;
    }
    if (owner == None) {
        cb(NULL, data);
        return;
    }
    if (PASTE_CB)
        paste_done(a, NULL);
    PASTE_CB = cb;
    PASTE_DATA = data;
    PASTE_TARGET = UTF8;
    PASTE_SEL = XA_PRIMARY;
    XConvertSelection(a->dpy, XA_PRIMARY, UTF8, PASTE, a->clip_win, CurrentTime);
    PASTE_TIMER = sx_after(a, 2000, paste_timeout, NULL);
    XFlush(a->dpy);
}

/* someone asked for our selection: its text, now */
static void primary_request(SxApp *a, XSelectionRequestEvent *rq, XSelectionEvent *out, Atom prop)
{
    char *t = PRIMARY_W && PRIMARY_TEXT ? PRIMARY_TEXT(PRIMARY_W) : NULL;
    if (!t)
        return;
    if (rq->target == TARGETS) {
        Atom list[] = { TARGETS, UTF8, XA_STRING, TEXT };
        XChangeProperty(a->dpy, rq->requestor, prop, XA_ATOM, 32, PropModeReplace, (unsigned char *) list, 4);
        out->property = prop;
    } else if (rq->target == UTF8 || rq->target == TEXT) {
        XChangeProperty(a->dpy, rq->requestor, prop, UTF8, 8, PropModeReplace, (unsigned char *) t, (int) strlen(t));
        out->property = prop;
    } else if (rq->target == XA_STRING) {
        char *l1 = sx_utf8_to_latin1(t);
        if (l1) {
            XChangeProperty(a->dpy, rq->requestor, prop, XA_STRING, 8, PropModeReplace, (unsigned char *) l1,
                            (int) strlen(l1));
            free(l1);
            out->property = prop;
        }
    }
    explicit_bzero(t, strlen(t));
    free(t);
}

/* ---- a picture pasted: image/png (else image/jpeg), also in pieces (INCR) ---- */
static Atom PASTE_IMG;
static void (*IMG_CB)(const unsigned char *bytes, size_t len, const char *ext, void *data);
static void *IMG_DATA;
static Atom IMG_TARGET;
static unsigned char *IMG_BUF;
static size_t IMG_LEN, IMG_CAP;
static int IMG_INCR, IMG_TIMER;

static void img_done(SxApp *a, int ok)
{
    void (*cb)(const unsigned char *, size_t, const char *, void *) = IMG_CB;
    void *data = IMG_DATA;
    IMG_CB = NULL;
    IMG_INCR = 0;
    if (IMG_TIMER) {
        sx_after_cancel(a, IMG_TIMER);
        IMG_TIMER = 0;
    }
    if (cb)
        cb(ok ? IMG_BUF : NULL, ok ? IMG_LEN : 0, ok ? (IMG_TARGET == PNG ? ".png" : ".jpg") : NULL, data);
    free(IMG_BUF);
    IMG_BUF = NULL;
    IMG_LEN = IMG_CAP = 0;
}

static void img_timeout(SxApp *a, void *data)
{
    (void) data;
    IMG_TIMER = 0;
    img_done(a, 0);
}

static int img_add(const unsigned char *p, size_t n)
{
    if (IMG_LEN + n > 64u * 1024 * 1024)        /* a picture, not a film */
        return 0;
    if (IMG_LEN + n > IMG_CAP) {
        size_t cap = IMG_CAP ? IMG_CAP : 65536;
        while (cap < IMG_LEN + n)
            cap *= 2;
        unsigned char *b = realloc(IMG_BUF, cap);
        if (!b)
            return 0;
        IMG_BUF = b;
        IMG_CAP = cap;
    }
    memcpy(IMG_BUF + IMG_LEN, p, n);
    IMG_LEN += n;
    return 1;
}

void sx_clip_get_image(SxApp *a, void (*cb)(const unsigned char *bytes, size_t len, const char *ext, void *data),
                       void *data)
{
    atoms(a);
    if (!PASTE_IMG)
        PASTE_IMG = XInternAtom(a->dpy, "SX_PASTE_IMG", False);
    if (!a->clip_win)
        a->clip_win = XCreateSimpleWindow(a->dpy, a->root, -10, -10, 1, 1, 0, 0, 0);
    if (XGetSelectionOwner(a->dpy, CLIPBOARD) == None) {
        cb(NULL, 0, NULL, data);
        return;
    }
    if (IMG_CB)
        img_done(a, 0);
    IMG_CB = cb;
    IMG_DATA = data;
    IMG_TARGET = PNG;
    XSelectInput(a->dpy, a->clip_win, PropertyChangeMask);     /* the pieces come as property changes */
    XConvertSelection(a->dpy, CLIPBOARD, PNG, PASTE_IMG, a->clip_win, CurrentTime);
    IMG_TIMER = sx_after(a, 5000, img_timeout, NULL);
    XFlush(a->dpy);
}

/* our picture paste's answers: 1 when it was one */
static int img_event(SxApp *a, XEvent *ev)
{
    if (!IMG_CB || !PASTE_IMG)
        return 0;
    if (ev->type == SelectionNotify && ev->xselection.requestor == a->clip_win &&
        (ev->xselection.property == PASTE_IMG || (ev->xselection.property == None && ev->xselection.target == IMG_TARGET))) {
        if (ev->xselection.property == None) {
            if (IMG_TARGET == PNG) {    /* no PNG: perhaps a JPEG */
                IMG_TARGET = JPEG;
                XConvertSelection(a->dpy, CLIPBOARD, JPEG, PASTE_IMG, a->clip_win, CurrentTime);
                XFlush(a->dpy);
            } else
                img_done(a, 0);
            return 1;
        }
        Atom type;
        int format;
        unsigned long n, left;
        unsigned char *got = NULL;
        if (XGetWindowProperty(a->dpy, a->clip_win, PASTE_IMG, 0, 64 * 1024 * 1024 / 4, True, AnyPropertyType, &type,
                               &format, &n, &left, &got) != Success) {
            img_done(a, 0);
            return 1;
        }
        if (type == INCR) {             /* in pieces: deleting it (done above) asks for the first */
            IMG_INCR = 1;
            if (got)
                XFree(got);
            XFlush(a->dpy);
            return 1;
        }
        int ok = got && format == 8 && img_add(got, n);
        if (got)
            XFree(got);
        img_done(a, ok && IMG_LEN);
        return 1;
    }
    if (IMG_INCR && ev->type == PropertyNotify && ev->xproperty.window == a->clip_win &&
        ev->xproperty.atom == PASTE_IMG && ev->xproperty.state == PropertyNewValue) {
        Atom type;
        int format;
        unsigned long n, left;
        unsigned char *got = NULL;
        if (XGetWindowProperty(a->dpy, a->clip_win, PASTE_IMG, 0, 64 * 1024 * 1024 / 4, True, AnyPropertyType, &type,
                               &format, &n, &left, &got) != Success) {
            img_done(a, 0);
            return 1;
        }
        if (!n) {                       /* the empty piece: that was all */
            if (got)
                XFree(got);
            img_done(a, IMG_LEN > 0);
            return 1;
        }
        int ok = got && img_add(got, n);
        if (got)
            XFree(got);
        if (!ok)
            img_done(a, 0);
        else if (IMG_TIMER) {           /* still coming: more time */
            sx_after_cancel(a, IMG_TIMER);
            IMG_TIMER = sx_after(a, 5000, img_timeout, NULL);
        }
        XFlush(a->dpy);
        return 1;
    }
    return 0;
}

int sx_clip_event(SxApp *a, XEvent *ev)
{
    if (img_event(a, ev))
        return 1;
    if (!a->clip_win)
        return 0;
    if (ev->type == SelectionClear && ev->xselectionclear.window == a->clip_win) {
        if (ev->xselectionclear.selection == XA_PRIMARY) {
            PRIMARY_W = NULL;           /* another program selected something: theirs now */
            PRIMARY_TEXT = NULL;
        } else {
            forget(a);                  /* someone else copied: ours is gone */
        }
        return 1;
    }
    if (ev->type == SelectionNotify && ev->xselection.requestor == a->clip_win) {
        /* the answer to our paste */
        if (ev->xselection.property == None) {
            if (PASTE_TARGET == UTF8) {     /* an old program: it may have it as STRING (Latin-1) */
                PASTE_TARGET = XA_STRING;
                XConvertSelection(a->dpy, PASTE_SEL ? PASTE_SEL : CLIPBOARD, XA_STRING, PASTE, a->clip_win, CurrentTime);
                XFlush(a->dpy);
                return 1;
            }
            paste_done(a, NULL);
            return 1;
        }
        Atom type;
        int format;
        unsigned long n, left;
        unsigned char *got = NULL;
        if (XGetWindowProperty(a->dpy, a->clip_win, PASTE, 0, 16 * 1024 * 1024, True, AnyPropertyType, &type, &format,
                               &n, &left, &got) == Success && got && type != INCR && format == 8) {
            char *text = type == XA_STRING ? sx_latin1_to_utf8((char *) got, n) : malloc(n + 1);
            if (text && type != XA_STRING) {
                memcpy(text, got, n);
                text[n] = 0;
            }
            if (text) {
                paste_done(a, text);
                free(text);
            } else {
                paste_done(a, NULL);
            }
        } else {
            paste_done(a, NULL);
        }
        if (got)
            XFree(got);
        return 1;
    }
    if (ev->type != SelectionRequest || ev->xselectionrequest.owner != a->clip_win)
        return 0;
    XSelectionRequestEvent *rq = &ev->xselectionrequest;
    XSelectionEvent out = { .type = SelectionNotify, .display = rq->display, .requestor = rq->requestor,
                            .selection = rq->selection, .target = rq->target, .time = rq->time,
                            .property = None };
    Atom prop = rq->property ? rq->property : rq->target;     /* very old programs give none */
    if (rq->selection == XA_PRIMARY)
        primary_request(a, rq, &out, prop);
    else if (a->clip_text && rq->selection == CLIPBOARD) {
        if (rq->target == TARGETS && CLIP_HTML) {          /* a web page's piece, and its text */
            Atom list[] = { TARGETS, HTML, UTF8, XA_STRING, TEXT };
            XChangeProperty(a->dpy, rq->requestor, prop, XA_ATOM, 32, PropModeReplace, (unsigned char *) list, 5);
            out.property = prop;
        } else if (rq->target == HTML && CLIP_HTML) {
            XChangeProperty(a->dpy, rq->requestor, prop, HTML, 8, PropModeReplace, (unsigned char *) CLIP_HTML,
                            (int) strlen(CLIP_HTML));
            out.property = prop;
        } else if (rq->target == TARGETS && (IMG_PNG || IMG_JPEG)) {     /* a picture, and its path */
            Atom list[6];
            int n = 0;
            list[n++] = TARGETS;
            if (IMG_PNG)
                list[n++] = PNG;
            if (IMG_JPEG)
                list[n++] = JPEG;
            list[n++] = UTF8;
            list[n++] = XA_STRING;
            list[n++] = TEXT;
            XChangeProperty(a->dpy, rq->requestor, prop, XA_ATOM, 32, PropModeReplace, (unsigned char *) list, n);
            out.property = prop;
        } else if ((rq->target == PNG && IMG_PNG) || (rq->target == JPEG && IMG_JPEG)) {
            int png = rq->target == PNG;
            XChangeProperty(a->dpy, rq->requestor, prop, rq->target, 8, PropModeReplace, png ? IMG_PNG : IMG_JPEG,
                            (int) (png ? IMG_PNG_LEN : IMG_JPEG_LEN));
            out.property = prop;
        } else if (rq->target == TARGETS) {
            Atom list[] = { TARGETS, UTF8, XA_STRING, TEXT, GNOME_FILES, URI_LIST };
            if (a->clip_timer && !a->clip_files)
                list[4] = SECRET;           /* a password: "don't keep me" */
            XChangeProperty(a->dpy, rq->requestor, prop, XA_ATOM, 32, PropModeReplace, (unsigned char *) list,
                            a->clip_files ? 6 : a->clip_timer ? 5 : 4);
            out.property = prop;
        } else if (rq->target == SECRET && a->clip_timer) {
            XChangeProperty(a->dpy, rq->requestor, prop, UTF8, 8, PropModeReplace, (unsigned char *) "secret", 6);
            out.property = prop;
        } else if (a->clip_files && rq->target == GNOME_FILES) {
            XChangeProperty(a->dpy, rq->requestor, prop, GNOME_FILES, 8, PropModeReplace,
                            (unsigned char *) a->clip_files, (int) strlen(a->clip_files));
            out.property = prop;
        } else if (a->clip_files && rq->target == URI_LIST) {
            /* the URIs without the first line, each ending in CR LF */
            const char *u = strchr(a->clip_files, '\n');
            size_t n = u ? strlen(u) * 2 + 4 : 4;
            char *list = malloc(n), *o = list;
            if (list) {
                for (const char *l = u ? u + 1 : ""; *l;) {
                    const char *e = strchr(l, '\n');
                    size_t k = e ? (size_t) (e - l) : strlen(l);
                    memcpy(o, l, k);
                    o += k;
                    *o++ = '\r';
                    *o++ = '\n';
                    if (!e)
                        break;
                    l = e + 1;
                }
                XChangeProperty(a->dpy, rq->requestor, prop, URI_LIST, 8, PropModeReplace, (unsigned char *) list,
                                (int) (o - list));
                free(list);
                out.property = prop;
            }
        } else if (rq->target == UTF8 || rq->target == TEXT) {
            XChangeProperty(a->dpy, rq->requestor, prop, UTF8, 8, PropModeReplace, (unsigned char *) a->clip_text,
                            (int) strlen(a->clip_text));
            out.property = prop;
        } else if (rq->target == XA_STRING) {          /* an old program: Latin-1 */
            char *l1 = sx_utf8_to_latin1(a->clip_text);
            if (l1) {
                XChangeProperty(a->dpy, rq->requestor, prop, XA_STRING, 8, PropModeReplace, (unsigned char *) l1,
                                (int) strlen(l1));
                free(l1);
                out.property = prop;
            }
        }
    }
    XSendEvent(a->dpy, rq->requestor, False, 0, (XEvent *) &out);
    XFlush(a->dpy);
    return 1;
}
