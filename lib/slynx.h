/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* libslynx: the slynx toolkit. Straight on Xlib, XRender and Xft, nothing else.
 * It grows one element at a time, as the slynx programs need them. */
#ifndef SLYNX_H
#define SLYNX_H

#include <X11/Xlib.h>
#include <stdint.h>
#include <X11/Xutil.h>
#include <X11/Xft/Xft.h>
#include <X11/extensions/Xrender.h>
#include <libintl.h>

/* translations (gettext, part of glibc): one text domain, "slynx", for every slynx program (po/).
 * _("…") a text people read; N_("…") marks one for xgettext where it can't be translated yet
 * (a static table), _() it where it is shown. */
#define _(s) gettext(s)
#define N_(s) (s)

typedef struct SxApp SxApp;
typedef struct SxWindow SxWindow;
typedef struct SxWidget SxWidget;
typedef struct SxScroll SxScroll;

/* ---- the theme: variables in ~/.config/slynx/theme, see theme.c and docs/theme.md ---- */
typedef struct {
    /* colours, by role */
    XftColor bg, surface, sidebar;          /* the window, things on it, the sidebar */
    XftColor fg, dim, disabled;             /* text: normal, quieter, switched off */
    XftColor accent, accent_text;           /* selection and the main button; text on it */
    XftColor border, focus, danger, ok;
    /* fonts: fontconfig names */
    char font[256], font_heading[256], font_small[256];
    /* shape and space, in pixels at scale 1 */
    int radius, border_width, padding, spacing;
    int hover, pressed;                     /* percent a colour changes on hover / when pressed */
    int bevel;                              /* 3D look: how strong, in percent; 0 flat (the default) */
    double scale;                           /* 0 = auto */
} SxTheme;

/* ---- the connection to X, shared by all windows of a program (app.c) ---- */
#define SX_MAX_WINDOWS 32
struct SxApp {
    Display *dpy;
    int screen;
    Window root;
    Visual *visual;
    Colormap cmap;
    int depth;
    XRenderPictFormat *format;      /* how XRender sees our windows' pixels */
    /* see-through windows (sx_argb_visual): 32 bits, the top 8 are alpha; a compositor blends them */
    Visual *argb_visual;
    Colormap argb_cmap;
    XRenderPictFormat *argb_format;
    int argb_windows;               /* sx_use_argb: this program's windows are see-through-able */
    double scale;                   /* the factor in use: 1 = 96 dpi */
    SxTheme theme;
    XftFont *font, *font_heading, *font_small, *font_bold;   /* the theme's fonts, at the scale; bold: the normal one */
    Atom wm_delete;                 /* the window manager's "please close" */
    XIM im;                         /* the input method: dead keys, compose, ä ö ü … */
    SxWindow *windows[SX_MAX_WINDOWS];
    int n_windows;
    int quit;
    /* other files to wait on besides X (a terminal's pty, a D-Bus connection or two): sx_watch */
    struct SxWatch {
        int fd;
        void (*ready)(SxApp *app, void *data);
        void *data;
    } watch[32];
    int n_watch;
    /* after a saved theme was read again (sx_main does that): what the program keeps itself
     * (a terminal's fonts and colours) */
    void (*on_theme)(SxApp *app, void *data);
    void *theme_data;
    /* a program's own settings were saved (settings.c): prog is whose */
    void (*on_settings)(SxApp *app, const char *prog, void *data);
    void *settings_data;
    /* events for windows that aren't ours (a tray icon we hold, the root window …) */
    void (*on_other)(SxApp *app, XEvent *ev, void *data);
    void *other_data;
    int stay;                       /* keep running with no window open (a service: slynxnote) */
    SxWindow *main_win;             /* sx_window_main: closing it ends the program, its other windows
                                     * (Checksums, Properties, a question) go with it */
    Window embed;                   /* the main window inside this one, not on the desktop (slynxterm
                                     * --into: slynxedit's terminal); 0: as usual */
    /* touch (touch.c): XInput2's raw touch events come besides the normal ones
     * and change nothing for the mouse */
    int xi_opcode;                  /* 0: no XInput2 2.2, so no touch */
    int touches;                    /* fingers down now, anywhere on the screen */
    Time touch_last;                /* the server time of the last finger event */
    int finger;                     /* the pointer event handled now came from a finger: sx_finger */
    int tmode;                      /* what the finger is doing now (touch.c: T_*) */
    int lp_id;                      /* the long-press timer */
    Window lp_win;                  /* where, and the finger's press */
    XButtonEvent lp_ev;
    int lp_swallow;                 /* the finger's lift after a long-press: eaten */
    int replay;                     /* touch.c hands a held-back press on: let it through */
    int sw_axis;                    /* a swipe: 0 up/down, 1 sideways */
    double sw_acc, sw_vel;          /* px not yet scrolled; speed in px/ms (for the glide) */
    int sw_last;                    /* the last position on the axis, and when */
    Time sw_last_t;
    int sw_glide;                   /* the glide's timer */
    int two_lifted;                 /* a two-finger tap: the first finger's lift was already eaten */
    Window clip_win;                /* owns the clipboard when we copied something (clip.c) */
    char *clip_text;
    char *clip_files;               /* copied files: "copy" or "cut", then a file:// URI per line */
    int clip_timer;
    unsigned theme_serial;          /* counts up whenever the theme is applied (icons drawn in its colours) */
};

SxApp *sx_open(void);                       /* NULL if there is no X display */

/* passwords through the Secret Service (secret.c): slynx-keyring on slynx, any other elsewhere.
 * attrs: key, value, …, NULL. 0: nothing answers, nothing found, or locked (then ask the person). */
int sx_secret_get(const char *const *attrs, char *out, size_t n);
int sx_secret_store(const char *label, const char *const *attrs, const char *secret);
int sx_secret_clear(const char *const *attrs);              /* how many went */
/* the language, done by sx_open; call it first where a program prints before it (--help) */
void sx_language_init(void);
int sx_languages(char (*out)[32], int max);
/* a text in your language, "" and NULL as they are (gettext("") would be the catalogue's header):
 * tab names, dropdown choices and tips go through it inside libslynx, so callers mark them N_() */
const char *sx_tr(const char *text);
const char *sx_language_code(void);   /* de, de_AT, pirate …; "" when English (docs in your language) */   /* installed: de, el, pirate … (their folder names) */
const char *sx_language(void);             /* the one chosen in slynxsys, NULL: the system's */
void sx_crash_log(void);                    /* crash.c: a crash leaves its stack in ~/.local/state/slynx/crash.log (sx_open calls it) */
int sx_argb_visual(SxApp *app);             /* find the 32-bit visual with alpha; 0 = this X has none */
int sx_use_argb(SxApp *app);                /* windows made from now on can be see-through; 0 = can't */
unsigned long sx_argb_pixel(const XftColor *c);   /* a colour as a pixel of a 32-bit window */
void sx_close(SxApp *app);
int sx_px(SxApp *app, int px);              /* pixels at scale 1 → pixels on this screen */
XftFont *sx_font_open(SxApp *app, const char *spec);   /* a fontconfig name, at the scale, drawn as the theme says */
void sx_font_name(SxApp *app, const char *spec, char *out, size_t n);   /* the full name sx_font_open opens */
/* touch (touch.c): sx_finger is 1 while a pointer event from a finger is handled */
void sx_touch_init(SxApp *app);
int sx_touch_event(SxApp *app, XEvent *ev);
int sx_touch_mark(SxApp *app, XEvent *ev);    /* 1: eaten (the fake second finger) */
int sx_finger(SxApp *app);
/* long-press = right-click (touch.c; window.c calls these) */
void sx_touch_arm(SxWindow *w, XButtonEvent *e);         /* a press that went through: long-press = right-click */
void sx_touch_hold(SxWindow *w, XButtonEvent *e);        /* a press held back: tap, swipe or long-press */
int sx_touch_motion(SxWindow *w, XMotionEvent *e);       /* 1: the finger's move was used here */
int sx_touch_released(SxWindow *w, XButtonEvent *e);     /* 1: the lift was used here */
void sx_main(SxApp *app);                   /* runs until the last window is closed */
/* call ready when fd can be read; up to 8 files; the same fd again replaces its ready */
int sx_watch(SxApp *app, int fd, void (*ready)(SxApp *app, void *data), void *data);   /* 0: no room */
void sx_unwatch(SxApp *app, int fd);
/* dbus.c: a D-Bus connection in the main loop; lost(app) when the bus goes away (may be NULL) */
struct DBusConnection;
int sx_dbus_watch(SxApp *app, struct DBusConnection *c, void (*lost)(SxApp *app));        /* not any more (before closing it) */
/* the clipboard (clip.c): text to it, for other programs' Paste; clear_ms > 0: gone again after
 * that long, if nothing else was copied meanwhile (a password). sx_main hands it the requests. */
void sx_clip_set(SxApp *app, const char *text, int clear_ms);
/* Paste: the clipboard's text to cb (NULL: none), now or once its owner answered */
void sx_clip_get(SxApp *app, void (*cb)(const char *text, void *data), void *data);
/* files, the way file managers pass them (Thunar, GTK's file dialogs, millerX): paths, cut or copied.
 * Pasting gives "copy\n/path\n/path…" or "cut\n…" (plain paths, decoded), NULL if there are none */
/* text the old X way (STRING: Latin-1) and ours (UTF-8), both ways; malloc'd. A character
 * Latin-1 hasn't becomes ? (text.c) */
char *sx_utf8_to_latin1(const char *s);
char *sx_latin1_to_utf8(const char *s, size_t n);
void sx_clip_set_files(SxApp *app, const char *const *paths, int n, int cut);
/* formatted text: html for programs that take text/html, text (NULL: the html itself) for the others */
void sx_clip_set_html(SxApp *app, const char *html, const char *text);
int sx_clip_set_image(SxApp *app, const char *path);      /* a picture to paste (PNG, its JPEG, its path); 0: unreadable */
/* a picture on the clipboard (image/png, else image/jpeg; big ones in pieces): cb(its bytes, how
 * many, ".png"/".jpg", data), or cb(NULL, 0, NULL, data) when there's none */
void sx_clip_get_image(SxApp *app, void (*cb)(const unsigned char *bytes, size_t len, const char *ext, void *data),
                       void *data);
void sx_clip_get_files(SxApp *app, void (*cb)(const char *files, void *data), void *data);
int sx_clip_event(SxApp *app, XEvent *ev);  /* 1: it was the clipboard's business */
/* the selection (PRIMARY), the X way: select = offered, middle click = paste. A widget with a
 * selection claims it; text() gives its selected text (malloc'd, NULL: none), only when someone
 * asks. Its destroy calls sx_primary_release. Never for a password field. */
void sx_primary_claim(SxWidget *w, char *(*text)(SxWidget *w));
void sx_primary_release(SxWidget *w);
void sx_primary_get(SxApp *app, void (*cb)(const char *text, void *data), void *data);  /* NULL: none */
int sx_after(SxApp *app, int ms, void (*cb)(SxApp *app, void *data), void *data);   /* once, in ms; an id */
void sx_after_cancel(SxApp *app, int id);

/* the theme (theme.c) */
void sx_color_mix(SxApp *app, const XftColor *a, const XftColor *b, int pct, XftColor *out);
const char *sx_theme_get(const char *name); /* any variable's final value; NULL if unknown */
int sx_theme_bool(const char *name, int dflt);  /* on/yes/true/1, off/no/false/0, else dflt */
const char *sx_theme_get_raw(const char *name);   /* as written: "$yellow" stays "$yellow" */
void sx_theme_set(SxApp *app, const char *name, const char *value);
void sx_theme_put(const char *name, const char *value);    /* several at once, then: */
void sx_theme_apply_now(SxApp *app);   /* live: everything redraws */
int sx_theme_save(SxApp *app);              /* writes what was set into the theme file; 0 = failed */
void sx_theme_reload(SxApp *app);           /* back to what the file says */
/* a theme was saved: every slynx program reads it again (sx_main does it; a program with its own
 * event loop, like the window manager, asks sx_theme_event and calls sx_theme_reload) */
void sx_theme_announce(SxApp *app);         /* sx_theme_save does it */
int sx_theme_event(SxApp *app, const XEvent *ev);
Atom sx_theme_atom(SxApp *app);

/* saved themes (theme.c): ~/.config/slynx/themes/<name>, the same format as the theme file */
typedef struct SxThemeFile SxThemeFile;
SxThemeFile *sx_theme_file_load(const char *path);          /* NULL: can't read it */
const char *sx_theme_file_get(SxThemeFile *tf, const char *name);   /* final value, $names followed */
void sx_theme_file_free(SxThemeFile *tf);
void sx_themes_dir(char *out, size_t n);                    /* yours: ~/.config/slynx/themes */
void sx_themes_system_dir(char *out, size_t n);             /* the ones that come with slynx */
int sx_theme_save_as(const char *name);                     /* the theme file as it is, under a name */
int sx_themes_fonts_everywhere(void);       /* the fonts as they are now into every saved theme of yours;
                                             * the number that couldn't be written */
int sx_theme_use_file(SxApp *app, const char *path);        /* it becomes the theme; everyone follows */

/* ---- a canvas: a pixmap to draw on, then shown in one go (draw.c) ---- */
typedef struct {
    SxApp *app;
    Pixmap pix;
    XftDraw *xft;
    Picture pic;                    /* the same pixmap for XRender: smooth shapes */
    GC gc;                          /* for copying it onto its window (the pixmap's own depth) */
    int w, h;
    XRectangle clips[8];            /* nested clips: each inside the one before (sx_canvas_clip) */
    int n_clips;
    int argb;                       /* 32 bits with alpha, for a see-through window (set before drawing) */
} SxCanvas;

void sx_canvas_resize(SxCanvas *c, SxApp *app, Drawable like, int w, int h);
void sx_canvas_free(SxCanvas *c);
void sx_canvas_show(SxCanvas *c, Window win);       /* copies it onto the window */
/* another program's window, its picture fitted into x, y, w, h (needs a compositor; a minimised
 * one has none): 1 if drawn (w_thumb.c) */
int sx_draw_window(SxCanvas *c, Window target, int x, int y, int w, int h);

/* a picture from pixels (0xAARRGGBB, rows top to bottom), drawn at any size: it fits inside the
 * box, keeps its shape, centred (image.c). For tray icons, theme icons, wallpapers. */
typedef struct {
    Display *dpy;
    Pixmap pix;
    Picture pic;
    int w, h;
} SxImage;
SxImage *sx_image_new(SxApp *app, const uint32_t *argb, int w, int h);
void sx_image_draw(SxCanvas *c, SxImage *im, int x, int y, int w, int h);
void sx_image_draw_faded(SxCanvas *c, SxImage *im, int x, int y, int w, int h, int percent);  /* 0 … 100 */
void sx_image_free(SxImage *im);
void sx_image_cover(SxImage *im, Picture dst, int x, int y, int w, int h, int percent);  /* fills, cut evenly (a wallpaper) */
SxImage *sx_image_load_cover(SxApp *app, const char *path, int w, int h);  /* read for that: PNG, JPEG, WebP, SVG */
int sx_path_on_network(const char *path);  /* NFS, SMB, FUSE (sshfs): never a wallpaper */
SxImage *sx_image_load(SxApp *app, const char *path, int size);   /* .svg (drawn at size) or .png */

/* pictures read (pic.c), no X in it (background workers use it): JPEG (shrunk while decoding, turned
 * as its EXIF says), PNG, WebP, SVG ourselves; others through ffmpeg (AVIF, HEIC, TIFF, GIF…, a
 * video's frame, a music cover) and pdftoppm (a PDF's first page) when they're there. box: the
 * size it's fitted into (0: as it is) */
enum { SX_PIC_NONE, SX_PIC_OWN, SX_PIC_FFPICTURE, SX_PIC_VIDEO, SX_PIC_AUDIO, SX_PIC_PDF, SX_PIC_BLEND };
const char *sx_pic_ext(const char *path);           /* "jpg", "" */
int sx_pic_kind(const char *path);                  /* SX_PIC_*: how a picture of it is made */
int sx_pic_is_picture(const char *path);            /* one read by us */
uint32_t *sx_pic_pixels(const char *path, int box, int *w, int *h);  /* 0xAARRGGBB */
uint32_t *sx_png_pixels(const char *path, int *w, int *h);            /* at its own size */
uint32_t *sx_svg_pixels(const char *path, int box, const char *css, int *w, int *h);   /* css may be NULL */
uint32_t *sx_pic_fit(uint32_t *px, int *w, int *h, int box);        /* shrunk, px freed (or kept) */
uint32_t *sx_pic_media(const char *path, int kind, int box, int timeout_ms, int *w, int *h);
SxImage *sx_pic_load(SxApp *app, const char *path, int box);       /* NULL: not one we read */
void sx_pic_helpers(int ffmpeg, int pdftoppm);      /* may they be used (slynxsys says) */
void sx_pic_blender(int use);                       /* blender-thumbnailer for .blend files (on by default) */
const char *sx_pic_blender_path(void);              /* where it is (PATH, /opt/blender*), NULL: none */
void sx_pic_tmp_init(void);                         /* a temporary folder of our own */
void sx_pic_tmp_done(void);
int sx_pic_tmp_png(char *out, size_t n);            /* a new temporary .png in it */
int sx_pic_save_png(const char *path, const uint32_t *px, int w, int h, const char *const *keys,
                    const char *const *values, int n);

/* icons by name from the icon theme (icon.c): the theme's, what it inherits, hicolor, pixmaps;
 * SVG before PNG at the same fit. sx_icon_theme: the theme in use (icon-theme, or auto) */
const char *sx_icon_theme(SxApp *app);
const char *sx_gtk_icon_theme(SxApp *app);  /* the icons that go with the GTK theme (gtk-theme) */
int sx_icon_theme_exists(const char *theme);
int sx_icon_path(SxApp *app, const char *name, int size, char *out, size_t n);
SxImage *sx_icon_load(SxApp *app, const char *name, int size);
SxImage *sx_icon_load_ours(SxApp *app, const char *name, int size);   /* only slynx's own, else NULL */
const char *sx_icon_for_file(const char *path, int is_dir);   /* the icon name a file gets, never NULL */
int sx_icons_ours_only(void);              /* icons-ours-only: slynx's own icons, and letters */
/* the program's letter (letters/s.svg for "Steam"); NULL if not drawn yet: then write `letter` */
SxImage *sx_icon_letter(SxApp *app, const char *label, int size, char letter[2]);

void sx_fill(SxCanvas *c, const XftColor *col, int x, int y, int w, int h);
void sx_rrect(SxCanvas *c, const XftColor *col, int x, int y, int w, int h, int r);   /* rounded */
void sx_rrect_border(SxCanvas *c, const XftColor *fill, const XftColor *border, int x, int y, int w,
                     int h, int r, int bw);
void sx_circle(SxCanvas *c, const XftColor *col, double cx, double cy, double radius);
void sx_triangle(SxCanvas *c, const XftColor *col, double x1, double y1, double x2, double y2, double x3, double y3);
void sx_line(SxCanvas *c, const XftColor *col, double x1, double y1, double x2, double y2, double width);
/* the 3D look (theme "bevel": 0 … 40 %, 0 = flat, the default): a soft gradient in the theme's own
 * tint inside a control's border, raised or sunken; nothing at 0 */
void sx_bevel(SxCanvas *c, SxApp *app, const XftColor *base, int x, int y, int w, int h, int r, int sunken);
/* only draw inside this from now on, and inside any clip already there (a scroll region's);
 * every clip needs its unclip, which goes back to the clip before */
void sx_canvas_clip(SxCanvas *c, int x, int y, int w, int h);
void sx_canvas_unclip(SxCanvas *c);
void sx_text(SxCanvas *c, XftFont *f, const XftColor *col, int x, int y, const char *s);  /* top left */
void sx_text_n(SxCanvas *c, XftFont *f, const XftColor *col, int x, int y, const char *s, int len);
int sx_text_width(SxApp *app, XftFont *f, const char *s);
int sx_text_width_n(SxApp *app, XftFont *f, const char *s, int len);
/* s cut to fit room pixels, with "…" at the end when it had to be (whole characters); into out */
void sx_text_fit(SxApp *app, XftFont *f, const char *s, int room, char *out, size_t n);
/* the same, cut in the middle: "holid…2024.jpg" (a file's number and ending stay) */
void sx_text_fit_middle(SxApp *app, XftFont *f, const char *s, int room, char *out, size_t n);
int sx_font_height(XftFont *f);
/* text.c: the same, with a fallback font for each character the font lacks (sx_text uses them) */
void sx_text_draw(SxCanvas *c, XftFont *f, const XftColor *col, int x, int y, const char *s, int len);
int sx_text_measure(SxApp *app, XftFont *f, const char *s, int len);
void sx_text_fonts_changed(Display *dpy);   /* the fonts were opened anew: forget the choices */

/* ---- widgets (widget.c and w_*.c) ---- */
typedef void (*SxCallback)(SxWidget *w, void *data);

typedef struct {
    const char *name;
    void (*paint)(SxWidget *w, SxCanvas *c);
    void (*size)(SxWidget *w, int *width, int *height);            /* what it would like */
    void (*press)(SxWidget *w, int x, int y, int button);          /* x, y inside the widget */
    void (*release)(SxWidget *w, int x, int y, int inside);
    void (*drag)(SxWidget *w, int x, int y);                       /* mouse moves while pressed */
    void (*motion)(SxWidget *w, int x, int y);                     /* mouse moves over it */
    int (*key)(SxWidget *w, KeySym ks, const char *text, unsigned state);   /* 1 = used it */
    void (*destroy)(SxWidget *w);
    int wheel;                      /* it uses the mouse wheel itself (a slider), once it was clicked */
    /* it scrolls inside itself (a long list): the wheel over it, dir -1 up / 1 down, at x, y in the
     * widget; 1 = it moved, 0 = it can't go further that way (then the page scrolls) */
    int (*scroll)(SxWidget *w, int x, int y, int dir);
    /* text that wraps: how tall it is at this width (a page lays it out with it); NULL: size's */
    int (*height_for)(SxWidget *w, int width);
    /* a finger swiping over it scrolls it (a list, text): its press waits until it is clear whether
     * it is a tap, a swipe or a long-press (touch.c). 0: a finger works on it like the mouse */
    int swipe;
} SxClass;

struct SxWidget {
    const SxClass *cls;
    SxWindow *win;
    int x, y, w, h;
    int visible, disabled, focusable;
    int hover, pressed, focus;
    SxCallback on_change;           /* clicked, ticked, moved, chosen, typed … */
    void *data;
    SxScroll *scroll;               /* inside a scroll region: placed by sx_scroll_place, else NULL */
    int cy;                         /* its top in the region's content (y moves as it scrolls) */
    int above;                      /* drawn after everything, scroll regions too (a floating list) */
    char *tip;                      /* sx_widget_tip: shown when the pointer rests on it (malloc'd) */
};

void sx_window_present(SxWindow *w);    /* to the front, also from minimized (the window manager asked) */
void sx_widget_place(SxWidget *w, int x, int y, int width, int height);
void sx_widget_size(SxWidget *w, int *width, int *height);
void sx_widget_show(SxWidget *w, int visible);
void sx_widget_disable(SxWidget *w, int disabled);
void sx_widget_on_change(SxWidget *w, SxCallback cb, void *data);
void sx_widget_tip(SxWidget *w, const char *text);   /* a tooltip on any widget (NULL: none) */
void sx_widget_changed(SxWidget *w);        /* for widgets: call the on_change */
void sx_widget_redraw(SxWidget *w);
void sx_widget_destroy(SxWidget *w);        /* takes it off its window and frees it */
void sx_widget_raise(SxWidget *w);          /* over all the others: drawn last, hit first */

enum { SX_LABEL_NORMAL, SX_LABEL_DIM, SX_LABEL_HEADING, SX_LABEL_SMALL, SX_LABEL_BOLD };
SxWidget *sx_label_new(SxWindow *win, const char *text, int style);
void sx_label_set(SxWidget *w, const char *text);

enum { SX_BUTTON_NORMAL, SX_BUTTON_ACCENT, SX_BUTTON_DANGER };
/* text over several lines, wrapped at the widget's width (a page's explanations) */
SxWidget *sx_para_new(SxWindow *win, const char *text, int style);   /* style: SX_LABEL_* */
/* a thin line between rows (1px, the theme's border softened); sx_rule_color for widgets that draw
 * their own rows (lists) */
SxWidget *sx_rule_new(SxWindow *win);
void sx_rule_color(SxApp *app, XftColor *out);
void sx_para_set(SxWidget *w, const char *text);
int sx_para_height(SxWidget *w, int width);  /* how tall it is at this width */

SxWidget *sx_button_new(SxWindow *win, const char *text, int kind);
void sx_button_set_text(SxWidget *w, const char *text);
/* an icon instead of the words (slynx's own icon, else the icon theme's), square, the tip shown
 * when the mouse rests on it; no icon found: the words stay. Set it before the window is shown
 * (or call sx_window_relayout after): it changes the button's size */
void sx_button_set_icon(SxWidget *w, const char *icon, const char *tip);

/* a small box in one colour; set: anything X knows as a colour, 0 = it isn't one */
SxWidget *sx_swatch_new(SxWindow *win);        /* a click on it is a change (sx_widget_on_change) */
int sx_swatch_set(SxWidget *w, const char *color);

/* a text shown in a font of its own: a font chooser's preview */
SxWidget *sx_sample_new(SxWindow *win, const char *text);
void sx_sample_set_font(SxWidget *w, const char *spec);    /* a fontconfig name */

SxWidget *sx_check_new(SxWindow *win, const char *text, int on);
SxWidget *sx_radio_new(SxWindow *win, const char *text, int group, int on);   /* same group: one of them */
SxWidget *sx_toggle_new(SxWindow *win, const char *text, int on);             /* a switch; get/set as a check */
SxWidget *sx_fold_header_new(SxWindow *win, const char *text, int open);     /* ▸ an accordion's header */
int sx_check_get(SxWidget *w);
void sx_check_set(SxWidget *w, int on);
void sx_check_set_text(SxWidget *w, const char *text);

SxWidget *sx_slider_new(SxWindow *win, int min, int max, int value, const char *unit);
int sx_slider_get(SxWidget *w);
void sx_slider_set(SxWidget *w, int value);
void sx_slider_quiet(SxWidget *w, int on);    /* no value beside it: a number box shows it */

/* a text of several lines to edit (w_text.c): rows = how high it likes to be; on_change after
 * every edit. Enter makes a new line, Tab goes on to the next field. */
SxWidget *sx_textbox_new(SxWindow *win, const char *text, int rows);
const char *sx_textbox_get(SxWidget *w);
void sx_textbox_set(SxWidget *w, const char *text);   /* the cursor at the start */
void sx_textbox_cursor_end(SxWidget *w);            /* …and after the last character */
void sx_textbox_chars(SxWidget *w, int chars);      /* as wide as this many characters */
void sx_textbox_wrap(SxWidget *w, int on);          /* long lines go on in the next row (off: run on to the right) */
int sx_textbox_rows_for(SxWidget *w, int width);    /* how many rows its text takes at this width (to grow it) */
int sx_textbox_row_height(SxWidget *w);             /* one row, in pixels */

/* a code editor (w_code.c): line numbers, selection, undo, the clipboard, colours by language */
SxWidget *sx_code_new(SxWindow *win);
void sx_code_set(SxWidget *w, const char *text);    /* a new text: no undo, not modified */
char *sx_code_get(SxWidget *w);                     /* the whole text, malloc'd */
void sx_code_reload(SxWidget *w, const char *text); /* the same, the cursor and view kept */
void sx_code_lang(SxWidget *w, const char *filename);   /* the colours: by its name (or #! line) */
int sx_code_modified(SxWidget *w);
void sx_code_saved(SxWidget *w);                    /* not modified any more */
void sx_code_tabs(SxWidget *w, int width, int spaces);
void sx_code_cursor(SxWidget *w, int *line, int *col);  /* from 1 */
void sx_code_goto(SxWidget *w, int line);
int sx_code_find(SxWidget *w, const char *needle, int back);   /* found and selected: 1 */
int sx_code_replace(SxWidget *w, const char *needle, const char *repl);       /* this one, then the next */
int sx_code_replace_all(SxWidget *w, const char *needle, const char *repl);   /* how many */
int sx_code_lines(SxWidget *w);
void sx_code_show_space(SxWidget *w, int on);   /* spaces as ·, tabs as → */
void sx_code_zoom(SxWidget *w, int points);     /* bigger / smaller than font-mono, in points */
void sx_code_wrap(SxWidget *w, int on);         /* long lines go on in the next row */
int sx_code_selection(SxWidget *w, size_t *from, size_t *to);   /* bytes in its text; 0: none (the cursor) */
/* marks: ranges of its text shown otherwise, moved along as it's edited (typing at a mark's edge
 * stays outside it); old: dim with a line through, new: on a faint accent ground, note: dotted under.
 * Lines with a mark get an accent bar in the margin; the current one is stronger. */
enum { SX_MARK_OLD = 1, SX_MARK_NEW, SX_MARK_NOTE };
typedef struct {
    size_t from, to;                    /* bytes in sx_code_get's text */
    int kind;
} SxCodeMark;
void sx_code_marks(SxWidget *w, const SxCodeMark *marks, int n);
int sx_code_marks_get(SxWidget *w, SxCodeMark *out, int max);     /* how many there are; as they are now */
void sx_code_mark_current(SxWidget *w, int i);                     /* -1: none */
void sx_code_select_bytes(SxWidget *w, size_t from, size_t to);    /* selected (or the cursor), in view */
void sx_code_replace_bytes(SxWidget *w, size_t from, size_t to, const char *text);   /* one undo step */
int sx_code_trim(SxWidget *w);                  /* trailing spaces away (one undo step); lines changed */
SxWidget *sx_entry_new(SxWindow *win, const char *text, const char *placeholder);
const char *sx_entry_get(SxWidget *w);
void sx_entry_set(SxWidget *w, const char *text);
void sx_entry_select(SxWidget *w, int from, int to);   /* bytes; to -1: the end. Typing replaces it */
void sx_entry_secret(SxWidget *w, int on);  /* a password: dots shown, one per character */
void sx_entry_live(SxWidget *w, int on);    /* on_change after every edit, not only on Enter */
void sx_entry_chars(SxWidget *w, int chars);    /* as wide as this many characters */
void sx_entry_digits(SxWidget *w, int on);      /* only 0 … 9 can be typed (a number) */
void sx_entry_spin(SxWidget *w, int min, int max);  /* a number with ▲▼ on the side (and ↑ ↓ keys) */

/* a tooltip (tip.c): text shown by the pointer once it rests half a second in the box (x, y, w, h:
 * in owner's window); it goes when the pointer leaves the box or the widget. One at a time. */
void sx_tip(SxWidget *owner, int x, int y, int w, int h, const char *text);
void sx_tip_hide(void);
void sx_tip_forget(SxWidget *w);            /* w goes away (window.c does it) */

SxWidget *sx_list_new(SxWindow *win, const char *const *items, int n, int selected);
/* row icons: small buttons at a row's right end, slynx's own icons (actions/),
 * quiet until the mouse is on the row, a tooltip each; set after sx_list_set_items (which clears
 * them). A click calls cb(w, row, action: its index); the row is chosen quietly first. */
typedef void (*SxListAction)(SxWidget *w, int row, int action, void *data);
void sx_list_on_action(SxWidget *w, SxListAction cb, void *data);
void sx_list_row_actions(SxWidget *w, int row, const char *const *icons, const char *const *tips, int n);
int sx_list_get(SxWidget *w);
void sx_list_set(SxWidget *w, int selected);
void sx_list_set_items(SxWidget *w, const char *const *items, int n, int selected);
/* a right click on a row (picked, without on_change) or under them (row -1) */
void sx_list_on_menu(SxWidget *w, void (*cb)(SxWidget *w, int row, void *data), void *data);
/* a list lying over other widgets right under a field (search hits): it places itself under the
 * field whenever it is drawn, paints its own background, and goes away when the keyboard leaves
 * both the field and the list */
void sx_list_floating(SxWidget *w, SxWidget *owner);

/* ---- suggestions under a field: type a part, pick a word (w_suggest.c) ----
 * One SxSuggest holds the words and the list; it can serve several fields. Words that start with
 * what was typed come first, then the ones that contain it; typed out in full counts as picked. */
typedef struct SxSuggest SxSuggest;
typedef void (*SxSuggestPicked)(SxWidget *entry, const char *word, void *data);
SxSuggest *sx_suggest_new(SxWindow *win, const char *const *words, int n);    /* copies the words */
void sx_suggest_attach(SxSuggest *s, SxWidget *entry, SxSuggestPicked picked, void *data);
void sx_suggest_hide(SxSuggest *s);
void sx_suggest_free(SxSuggest *s);         /* the words; the list widget goes with its window */
SxSuggest *sx_suggest_fonts(SxWindow *win);  /* every font family fontconfig knows */

/* ---- a font chooser: name with suggestions, size, pt/px, bold, a sample (w_font.c) ----
 * It makes its widgets; you place them (sx_font_chooser_widgets: the line, then the sample). */
typedef struct SxFontChooser SxFontChooser;
SxFontChooser *sx_font_chooser_new(SxWindow *win, SxSuggest *families,
                                   void (*changed)(SxFontChooser *fc, void *data), void *data);
void sx_font_chooser_set(SxFontChooser *fc, const char *spec);   /* a fontconfig name */
const char *sx_font_chooser_get(SxFontChooser *fc);              /* the fontconfig name now */
int sx_font_chooser_widgets(SxFontChooser *fc, SxWidget ***line, SxWidget **sample);  /* n in line */
void sx_font_chooser_refresh(SxFontChooser *fc);   /* the sample again (the drawing settings changed) */
void sx_font_chooser_free(SxFontChooser *fc);      /* its data; the widgets go with their window */

/* ---- a whole palette from one colour (palette.c): dark or light and a colour harmony ---- */
#define SX_N_HARMONIES 6
extern const char *const SX_HARMONIES[SX_N_HARMONIES];  /* monochromatic … tetradic */
typedef struct {
    char colors[3][8];                      /* the harmony's three: yours and two more */
    char background[8], surface[8], sidebar[8], border[8];
    char foreground[8], dim[8], disabled[8];
    char accent[8], focus[8], danger[8], ok[8];
    char desktop[8], desktop_to[8];
} SxPalette;
/* tint: -1 pure greys, 0 … 2 greys with a hint of colour 1 … 3; depth 0 … 100: how far the desktop
 * gradient goes towards black (dark) or white (light); own: colours 2 and 3 chosen by hand
 * ("#rrggbb"; NULL or "" each: the harmony's); returns 0 if base isn't #rrggbb */
int sx_palette_make(const char *base, const char *const own[2], int light, int harmony, int tint, int depth,
                    SxPalette *out);
int sx_color_hue(const char *hex, double *hue);                    /* palette.c: 0 = not #rrggbb */
int sx_color_at_hue(const char *hex, double hue, char out[8]);      /* same S and L, another hue */
/* the colour wheel (w_wheel.c): three dots on a ring of hues, dragged round */
SxWidget *sx_wheel_new(SxWindow *win);
void sx_wheel_set(SxWidget *w, const char colors[3][8]);
int sx_wheel_moved(SxWidget *w, int *which, char out[8]);           /* after its on_change */
void sx_theme_harmony(char out[3][8]);      /* the theme's three harmony colours now ("#rrggbb") */
double sx_contrast(const char *a, const char *b);      /* WCAG: 1 … 21; text wants 4.5 */

/* the theme as it is now, small: a desktop, a window with sidebar, buttons, a field, a terminal
 * (w_preview.c) */
SxWidget *sx_preview_new(SxWindow *win);
void sx_preview_set_file(SxWidget *w, const char *path);   /* show a saved theme instead (NULL: the live one) */

/* ---- the colour chooser (w_colorpick.c): a small window at x, y (on the screen) with a
 * saturation/brightness square, a hue strip, the #rrggbb, the theme's colours and some more.
 * Every change goes to picked at once; a click outside or Escape closes it. */
void sx_color_pick(SxApp *app, int x, int y, const char *hex, void (*picked)(const char *hex, void *data), void *data);

/* ---- a colour field: "#rrggbb" and a box showing it; taken once it is a whole colour (w_color.c).
 * A click on the box opens the colour chooser. */
typedef struct SxColorField SxColorField;
SxColorField *sx_color_field_new(SxWindow *win, void (*changed)(SxColorField *cf, void *data), void *data);
void sx_color_field_set(SxColorField *cf, const char *color);   /* #rrggbb, or a name X knows (shown as #rrggbb) */
const char *sx_color_field_get(SxColorField *cf);
int sx_color_field_widgets(SxColorField *cf, SxWidget ***line);   /* the field, the box */
void sx_color_field_free(SxColorField *cf);

SxWidget *sx_dropdown_new(SxWindow *win, const char *const *items, int n, int selected);
int sx_dropdown_get(SxWidget *w);
void sx_dropdown_set(SxWidget *w, int selected);
void sx_dropdown_set_items(SxWidget *w, const char *const *items, int n, int selected);

/* tabs: a row of names, one chosen (accent bar under it); on_change: another was chosen (w_tabs.c) */
SxWidget *sx_tabs_new(SxWindow *win, const char *const *names, int n, int selected);
int sx_tabs_get(SxWidget *w);
void sx_tabs_set(SxWidget *w, int selected);
/* × on each tab (and a middle click): on_close(i), the program decides; marked: ● instead (not saved) */
void sx_tabs_closable(SxWidget *w, void (*on_close)(SxWidget *w, int i, void *data), void *data);
void sx_tabs_mark(SxWidget *w, int i, int on);
void sx_tabs_brand(SxWidget *w, int on);    /* "slynxterm": "term" bold in the accent colour */
/* a slynx program's name in two colours: where its own part (in the accent) starts: "slynxterm" → 5
 * ("term"), "millerSX" → 6 ("SX"); -1: not one of ours */
int sx_brand_split(const char *name);

/* a question in a small window of its own over parent (ask.c): the text, buttons left to right
 * (the last is Enter's and is drawn as the main one; Escape or the window's × is button 0, so put
 * Cancel first); answer(button) once */
void sx_ask(SxApp *app, SxWindow *parent, const char *title, const char *text, const char *const *buttons, int n,
            void (*answer)(int button, void *data), void *data);
/* the same with a field (a name): its text selected up to select_to bytes (-1 all); Enter in it is
 * the last button; answer(button, text) */
void sx_ask_text(SxApp *app, SxWindow *parent, const char *title, const char *text, const char *value, int select_to,
                 const char *const *buttons, int n, void (*answer)(int button, const char *text, void *data), void *data);
/* all of it (the two above are made of it): a field, a tick box, danger (the last button red, the
 * keyboard on the first), esc_minus (Escape and × answer -1, not button 0); answer once */
typedef struct {
    const char *value;              /* a field with this text (NULL: none) */
    int select_to;                  /* its text selected up to here (-1 all) */
    const char *tick;               /* a tick box under the text (NULL: none) */
    int danger, esc_minus;
    int red;                        /* the last button red, but Enter still on it (Log out, Power off) */
    int secret;                     /* the field is a password: dots, wiped from memory after the answer */
    const char *const *suggest;     /* words offered under the field as you type (servers …), or NULL */
    int n_suggest;
} SxAskOpts;
typedef void (*SxAskAnswer)(int button, const char *text, int ticked, void *data);
SxWindow *sx_ask_full(SxApp *app, SxWindow *parent, const char *title, const char *text, const char *const *buttons,
                      int n, const SxAskOpts *o, SxAskAnswer answer, void *data);   /* its window (to raise it) */

/* fold: sections that open one at a time, with tick boxes in columns (w_fold.c) */
SxWidget *sx_fold_new(SxWindow *win);
int sx_fold_section(SxWidget *w, const char *label);                   /* its index */
int sx_fold_item(SxWidget *w, int section, const char *label, int checked, void *data);
void sx_fold_clear(SxWidget *w);
int sx_fold_count(SxWidget *w);
int sx_fold_checked(SxWidget *w, int item);
void sx_fold_set_checked(SxWidget *w, int item, int on);
void *sx_fold_data(SxWidget *w, int item);
int sx_fold_selected(SxWidget *w);                                     /* -1 none */
void sx_fold_select(SxWidget *w, int item);
int sx_fold_item_section(SxWidget *w, int item);
void sx_fold_move(SxWidget *w, int item, int section);
void sx_fold_filter(SxWidget *w, const char *text);
void sx_fold_on_select(SxWidget *w, SxCallback cb, void *data);        /* on_change: a tick changed */
int sx_fold_last_changed(SxWidget *w);
/* ★ on an item (and its section's header while one of its items has it): something new */
void sx_fold_set_mark(SxWidget *w, int item, int on);
int sx_fold_marked(SxWidget *w, int item);
/* a section was opened by a click: cb(w, data), sx_fold_open_section says which */
void sx_fold_on_open(SxWidget *w, SxCallback cb, void *data);
int sx_fold_open_section(SxWidget *w);                                  /* -1 none */
/* an item's name dragged out of the fold: cb with the pointer in the window while it moves
 * (drop 0) and once when it's let go (drop 1). Only with this set does a name drag at all. */
typedef void (*SxFoldDrag)(SxWidget *w, int item, int wx, int wy, int drop, void *data);
void sx_fold_on_drag(SxWidget *w, SxFoldDrag cb, void *data);

/* tree: two levels, sorted by dragging: items on their own on top, then groups with their items
 * (w_tree.c; slynxsys → slynxnav's "Your menu") */
SxWidget *sx_tree_new(SxWindow *win);
int sx_tree_add_group(SxWidget *w, const char *label, void *data);       /* at the end; its row */
int sx_tree_add_item(SxWidget *w, int group, const char *label, void *data);   /* group -1: on its own */
int sx_tree_insert_group(SxWidget *w, int after, const char *label, void *data);  /* after -1: at the end; kept while empty */
/* rows always there, above and below (dimmed, a lock; never moved); NULL: none */
void sx_tree_set_fixed(SxWidget *w, const char *top, const char *bottom);
void sx_tree_remove(SxWidget *w, int row);              /* a group with its items; an emptied group goes */
int sx_tree_marked_count(SxWidget *w);                  /* Ctrl / Shift + click marked */
int sx_tree_remove_marked(SxWidget *w, int row);        /* all marked out (none: row); how many programs went */
void sx_tree_clear(SxWidget *w);
int sx_tree_count(SxWidget *w);
int sx_tree_is_group(SxWidget *w, int row);
int sx_tree_depth(SxWidget *w, int row);                /* 1: inside the group above it */
int sx_tree_group_size(SxWidget *w, int row);           /* a group's items */
void *sx_tree_data(SxWidget *w, int row);
const char *sx_tree_label(SxWidget *w, int row);
void sx_tree_set_label(SxWidget *w, int row, const char *label);
int sx_tree_find(SxWidget *w, void *data);              /* an item's row, -1 */
int sx_tree_find_group(SxWidget *w, const char *label);
int sx_tree_selected(SxWidget *w);
void sx_tree_select(SxWidget *w, int row);
void sx_tree_on_menu(SxWidget *w, SxCallback cb, void *data);   /* a right click / the Menu key */
int sx_tree_menu_at(SxWidget *w);                       /* the row it was on, -1 empty space */
/* a drag from another widget, (wx, wy) in the window: a line shows where it would go (label
 * carried next to it); 0 = not over the tree (the line goes) */
int sx_tree_drop_hint(SxWidget *w, int wx, int wy, const char *label);
int sx_tree_drop_new(SxWidget *w, int wx, int wy, const char *label, void *data);  /* its row, -1 */
int sx_tree_drop_move(SxWidget *w, int row, int wx, int wy);   /* an item already in it */

/* sidebar: pages to pick, under headings that can't be picked (w_sidebar.c); on_change: picked */
SxWidget *sx_sidebar_new(SxWindow *win);
void sx_sidebar_heading(SxWidget *w, const char *text);
void sx_sidebar_item(SxWidget *w, const char *text, int id);
int sx_sidebar_get(SxWidget *w);                    /* the picked item's id, -1 none */
void sx_sidebar_set(SxWidget *w, int id);           /* pick it, without on_change */
void sx_sidebar_show_item(SxWidget *w, int id, int visible);   /* a heading hides with all its items */
void sx_sidebar_item_icon(SxWidget *w, int id, const char *icon);  /* an icon in front of it */

/* ---- scrolling: a region of the window whose widgets move together (scroll.c) ----
 * Widgets placed with sx_scroll_place keep a position in the content; the window moves, clips and
 * hit-tests them, scrolls with the wheel, draws a bar, and scrolls a widget into view when it gets
 * the keyboard. */
struct SxScroll {
    SxWindow *win;
    int x, y, w, h;                 /* the region, in the window */
    int offset, content;            /* how far it is scrolled; how tall the content is */
};
SxScroll *sx_scroll_new(SxWindow *win);
void sx_scroll_area(SxScroll *s, int x, int y, int w, int h);
void sx_scroll_place(SxScroll *s, SxWidget *wd, int x, int cy, int width, int height);
void sx_scroll_content(SxScroll *s, int height);
void sx_scroll_to(SxScroll *s, int offset);
void sx_scroll_show(SxScroll *s, SxWidget *wd);    /* scroll just enough to show it */
int sx_scroll_bar(SxScroll *s, int *x, int *y, int *w, int *h);   /* the bar's thumb; 0 = no bar */

/* ---- menus (menu.c) ---- */
typedef struct SxMenu SxMenu;
typedef void (*SxMenuAction)(SxMenu *m, int item, void *data);
SxMenu *sx_menu_new(SxApp *app);
void sx_menu_add(SxMenu *m, const char *label, SxMenuAction act, void *data);
void sx_menu_add_check(SxMenu *m, const char *label, int on, SxMenuAction act, void *data);
void sx_menu_add_sub(SxMenu *m, const char *label, SxMenu *sub);    /* the menu owns sub from now on */
void sx_menu_add_separator(SxMenu *m);
int sx_menu_count(SxMenu *m);
void sx_menu_size(SxMenu *m, int *w, int *h);    /* how big it opens (to put it above a bar) */
void sx_menu_disable(SxMenu *m, int item);  /* greyed out (item: its number, sx_menu_count - 1 for the last) */
void sx_menu_free(SxMenu *m);               /* with its submenus; not while it's open */
void sx_menu_on_done(SxMenu *m, void (*done)(SxMenu *m, void *data), void *data);  /* it closed */
void sx_menu_popup(SxMenu *m, int x, int y, int clicked);    /* clicked: opened by a mouse press */
void sx_menu_popup_at_pointer(SxMenu *m, int clicked);

/* ---- a window: its widgets, the mouse, the keyboard focus (window.c) ---- */
typedef void (*SxPaint)(SxWindow *w, SxCanvas *c, void *data);    /* background, before the widgets */
typedef void (*SxLayout)(SxWindow *w, void *data);                 /* place the widgets for w->w × w->h */

#define SX_MAX_WIDGETS 256
#define SX_MAX_SCROLLS 4
struct SxWindow {
    SxApp *app;
    Window win;
    SxCanvas canvas;
    int w, h;
    int popup;                      /* SX_POPUP_*: no frame; how it takes the mouse and keyboard */
    int dirty, closing;
    SxPaint paint;
    SxLayout layout;
    void *data;
    SxWidget *widgets[SX_MAX_WIDGETS];
    int n_widgets;
    SxWidget *hover, *grab, *focus;
    SxScroll *scrolls[SX_MAX_SCROLLS];
    int n_scrolls;
    SxScroll *bar_drag;             /* a scroll bar being dragged */
    int bar_from, bar_offset;
    XIC ic;
    Time last_click;
    int keyboard;                   /* the keyboard was used last: show the focus ring */
    void (*on_close)(SxWindow *w, void *data);     /* the × was clicked; NULL = just close */
    void (*on_destroy)(SxWindow *w, void *data);   /* it's gone (also a popup closed by a click outside) */
    void (*on_outside)(SxWindow *w, void *data);   /* a menu: a click outside all its windows */
    void (*on_xevent)(SxWindow *w, XEvent *ev, void *data);   /* everything the window doesn't handle */
    int (*on_key)(SxWindow *w, KeySym ks, unsigned state, void *data);   /* first look at a key; 1 = used it */
    void (*on_focus)(SxWindow *w, SxWidget *wd, void *data);          /* the keyboard went to wd */
    char name[32];                  /* sx_window_new_named: its size is remembered under it; "" none */
};

/* popups: a dropdown's list takes everything; a menu shares the mouse with its submenus */
enum { SX_POPUP_NONE, SX_POPUP_LIST, SX_POPUP_MENU, SX_POPUP_SUBMENU, SX_POPUP_BUBBLE };

/* width, height, min sizes in pixels at scale 1 */
void sx_window_main(SxWindow *w);     /* the program's main window: closed, the program ends */
SxWindow *sx_window_new(SxApp *app, const char *title, int width, int height, int min_w, int min_h,
                        SxPaint paint, SxLayout layout, void *data);
SxWindow *sx_window_new_hidden(SxApp *app, const char *title, int width, int height, int min_w, int min_h,
                               SxPaint paint, SxLayout layout, void *data);   /* not shown yet */
/* opens at the size it had when it was last closed (~/.config/aicove/windows); every window opens
 * inside the screen's free area */
SxWindow *sx_window_new_named(SxApp *app, const char *name, const char *title, int width, int height, int min_w,
                              int min_h, SxPaint paint, SxLayout layout, void *data);
SxWindow *sx_popup_new(SxApp *app, int x, int y, int width, int height, SxPaint paint, SxLayout layout,
                       void *data);   /* x, y, sizes in real pixels */
/* a bubble: no frame like a popup, but it takes neither mouse nor keyboard (a notification) */
SxWindow *sx_bubble_new(SxApp *app, int x, int y, int width, int height, SxPaint paint, SxLayout layout,
                        void *data);
void sx_window_move(SxWindow *w, int x, int y, int width, int height);   /* real pixels */
void sx_window_close(SxWindow *w);          /* closed after the current event */
/* a window's title, any characters: as UTF-8 (_NET_WM_NAME, what panels read) and the old way
 * (WM_NAME), both; and reading one back, whichever way it was set (window.c) */
void sx_set_title(SxApp *app, Window win, const char *utf8);
void sx_title_of(Display *dpy, Window win, char *out, size_t n);    /* "" when it has none */
void sx_window_redraw(SxWindow *w);         /* painted again after the current event */
void sx_window_flush(SxWindow *w);          /* painted now, if something changed (before a slow step) */
void sx_window_relayout(SxWindow *w);
void sx_window_add(SxWindow *w, SxWidget *wd);   /* widgets add themselves in their _new */
void sx_window_focus(SxWindow *w, SxWidget *wd);
/* files dropped onto the window from a file manager (dnd.c, XDND): cb gets their local paths */
void sx_window_take_drops(SxWindow *w, void (*cb)(SxWindow *w, char **paths, int n, void *data), void *data);
void sx_drop_where(SxWindow *w, int *x, int *y);                 /* in the drop's cb: where in w */
/* while files are dragged over w (after sx_window_take_drops): cb(x, y in w, 0) as they move,
 * cb(…, 1) once when they leave or are dropped (millerSX: a folder held under a drag opens) */
void sx_window_drop_over(SxWindow *w, void (*cb)(SxWindow *w, int x, int y, int gone, void *data), void *data);
int sx_drop_action(SxWindow *w);    /* in the drop's cb: 0 copy, 1 move, 2 link, 3 ask (right-button drag, Alt) */
int sx_drag_files(SxWindow *w, char *const *paths, int n);       /* a drag of these, till the button's up */
int sx_drop_event(SxWindow *w, XEvent *ev);     /* window.c hands it every event first */
void sx_drop_forget(SxWindow *w);

/* ---- for widgets: sizes and state colours (widget.c, w_basic.c) ---- */
int sx_control_height(SxApp *app);          /* a button's, a field's height */
void sx_state_color(SxWidget *w, const XftColor *base, XftColor *out);   /* base, lighter on hover, … */
void sx_focus_ring(SxWidget *w, SxCanvas *c, int x, int y, int width, int height);

/* a program's own settings: ~/.config/slynx/<prog>, set in slynxsys (settings.c) */
const char *sx_setting_get(const char *prog, const char *key);   /* NULL: not set */
int sx_setting_bool(const char *prog, const char *key, int dflt);

/* ---- your servers (servers.c) ----
 * sx_ssh_servers: ~/.ssh/config's Host names (patterns left out), with user@hostname as far as it
 * says; sx_server_hidden: hidden from the lists (git hosts by default; servers.conf decides) */
int sx_ssh_servers(char (*names)[128], char (*where)[256], int max);
int sx_server_git_host(const char *name, const char *where);
int sx_server_hidden(const char *name, const char *where);
void sx_server_set_hidden(const char *name, int hide);
int sx_setting_int(const char *prog, const char *key, int dflt, int min, int max);
void sx_setting_put(const char *prog, const char *key, const char *value);   /* slynxsys */
int sx_settings_save(SxApp *app, const char *prog);                         /* slynxsys; 1 done */
void sx_settings_forget(const char *prog);                                  /* slynxsys: Revert */
int sx_settings_event(SxApp *app, const XEvent *ev, char *prog, size_t n);  /* sx_main */

/* a file in your config folder ($XDG_CONFIG_HOME, else ~/.config): rel like "slynx/bar" (theme.c) */
void sx_config_path(const char *rel, char *out, size_t n);
#include "json.h"                                /* JSON, slynx's own (json.c) */
/* str.c: small text things, once for all (see there) */
char *sx_trim(char *s);                                       /* both ends, in place; s */
void sx_pct_decode(const char *s, char *out, size_t n);       /* %20 → space */
int sx_uri_path(const char *uri, char *out, size_t n);        /* file:// URI (or /path) → path; 0 not local */
int sx_fold_prefix(const char *s, const char *pre);           /* case alike in every script */
int sx_fold_contains(const char *s, const char *part);        /* the same anywhere: every search box */
int sx_mkdirs(const char *dir, int mode);       /* mkdir -p; 0 when it's there now */
int sx_trash(const char *path);                 /* into the freedesktop trash (trash.c); 0 done */
int sx_trash_dir_ok(const char *dir, int closed);   /* a trash folder to use; closed (a disk's): no link, yours, 0700 */
int sx_mkdirs_for(const char *file, int mode);  /* the folders a file will be in */

/* ---- starting programs, the same way everywhere (spawn.c) ---- */
void sx_spawn(char *const argv[], const char *dir);          /* detached, clean, in dir (else home) */
void sx_spawn_sh(const char *cmd, const char *dir);          /* through /bin/sh -c */
void sx_spawn_terminal(char *const argv[], const char *dir); /* in your terminal; argv NULL: just it */
const char *sx_terminal(void);                               /* $TERMINAL if there, else slynxterm, xterm */
const char *sx_sh_quote(const char *s, char *out, size_t n); /* one safe word for sh: 'it'\''s' */
int sx_in_path(const char *prog);
int sx_which(const char *prog, char *out, size_t n);         /* its full path; also sbin and ~/bin */
/* run.c: a program run (no shell) and what it said; see there */
enum { SX_RUN_STDERR = 1, SX_RUN_QUIET = 2 };               /* stderr into the output (2>&1), or away (2>/dev/null) */
typedef void (*SxRunDone)(SxApp *app, int code, const char *out, void *data);
int sx_run(char *const argv[], const char *input, const char *dir, int flags, char **out);   /* exit code */
pid_t sx_run_async(SxApp *app, char *const argv[], const char *input, const char *dir, int flags,
                   SxRunDone done, void *data);              /* its group (kill(-pid)), or -1 */
void sx_run_free(char *out);                                 /* wiped, then freed */
/* every file this process has open from fd up closed: in a child after fork, before exec (safe
 * there). closefrom/close_range came with glibc 2.34; Slackware 15.0 has 2.33, so: the kernel's
 * close_range itself, else one by one */
void sx_close_from(int fd);
int sx_next_line(const char **pos, char *line, size_t n);    /* through out a line at a time; 0 at the end */
int sx_proc_running(const char *name);

/* ---- the installed programs: their .desktop files, who opens what, starting one (apps.c) ---- */
typedef struct {
    char *id;                       /* desktop file id, e.g. "firefox.desktop" */
    char *file;                     /* where it was found */
    char *name, *comment, *exec, *path;
    char *categories, *mimetypes;   /* as in the file: "Network;WebBrowser;", "text/html;…" */
    char *icon;                     /* Icon=: an icon theme's name, or a file */
    int terminal;
    int cat;                        /* index into SX_CATEGORIES */
} SxProgram;
extern const char *SX_CATEGORIES[];  /* the menu's: AI, Accessories, … Other */
extern const int SX_N_CATEGORIES;
SxProgram **sx_programs_load(int *n);           /* every one to show, by category, then name */
void sx_programs_free(SxProgram **v, int n);
SxProgram *sx_program_read(const char *file);   /* one .desktop file, shown or not; NULL: not a program */
void sx_program_free(SxProgram *p);
char **sx_program_argv(const SxProgram *p, const char *file);   /* Exec as arguments; file may be NULL */
void sx_strv_free(char **v);
void sx_program_run(const SxProgram *p, const char *file);      /* in its Path, its terminal if it asks */
void sx_program_run_many(const SxProgram *p, char *const *files, int n);   /* %F/%U: all at once, else one each */
void sx_mime_type(const char *path, char *out, size_t n);       /* "text/markdown" */
void sx_mime_by_name(const char *path, char *out, size_t n);    /* by the name only (fast), "" none */
void sx_mime_content(int on);    /* sx_mime_type also reads the content: another family than the name wins */
int sx_programs_for(SxProgram **all, int n, const char *mime, SxProgram ***out);   /* who opens it */
void sx_default_program(const char *mime, char *out, size_t n); /* your default's id, "" none */
int sx_set_default_program(const char *mime, const char *id);    /* ~/.config/mimeapps.list; 1 done */

#endif
