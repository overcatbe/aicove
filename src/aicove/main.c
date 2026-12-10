/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* AIcove: slynx's AI app. Personas on the left, the chat with the chosen one on the right, its
 * answer word by word as the model writes it. Over the chat: slynxsys's models in a dropdown and
 * Start / Stop. They start exactly as slynxsys starts them (its llama.c is built in: the same model
 * files, folder, GPU layers, context and options); the persona's own settings (persona.c) go with
 * every message and win over the model's wherever llama-server takes them per message. Nothing
 * starts by itself. Each persona keeps its chat while the window is open; saving chats comes next
 * (histories).
 *
 *   Enter sends (not while an answer comes), Shift+Enter a new line, Escape stops an answer. Right-click the chat: Copy. */
#define _GNU_SOURCE
#include "../settings/window.h"
#include "chooser.h"
#include "knowwin.h"
#include "askpass.h"
#include "chat.h"
#include "editor.h"
#include "face.h"
#include "history.h"
#include "jobs.h"
#include "jobwin.h"
#include "aitools.h"
#include "picwin.h"
#include "plist.h"
#include "log.h"
#include "persona.h"
#include "stream.h"
#include "voice.h"
#include "listen.h"
#include "longchat.h"
#include "knowledge.h"
#include "files.h"
#include "machines.h"
#include "writewin.h"
#include "never.h"
#include "app.h"
#include "md.h"
#include "../settings/llama.h"
#include "../settings/remote.h"
#include "../settings/tools.h"
#include "../settings/sys.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>

static struct {
    SxApp *app;
    SxWindow *win;
    Persona *p;
    int np, cur;
    const char **names;
    SxWidget *list, *title, *model, *input, *send, *fresh, *add;
    SxWidget *del;                  /* the open chat into the trash (once it has a file) */
    SxWidget *chat_title;           /* the chat's own name, next to the persona's: Enter keeps it */
    SxWidget *portrait;             /* the persona's face at the top right, its ring while it works */
    SxWidget *log;                  /* the strip at the bottom: what's happening */
    SxWidget *menu;                 /* the person button: the persona bar open / closed */
    SxWidget *hist;                 /* the list button: the chosen persona's saved chats */
    SxWidget *edit;                 /* ✎: the chosen persona's window */
    SxWidget *settings;             /* ⚙: Settings → Models */
    SxWidget *stopall;              /* Stop all: the model and the helpers marked for it */
    SxWidget *mic;                  /* 🎤 beside Send: hold to talk (listen.c) */
    int mic_on;                     /* held: recording */
    SxWidget *agent;                /* the agent: every persona's jobs */
    SxWidget *writing;              /* ✎: the Writing window */
    SxWidget *clock;                /* the clock: the chosen persona's jobs */
    int chosen;                     /* a persona has been chosen (at the start: nobody) */
    char (*files)[CHAT_FILE];       /* each persona's chat: its file in chats/ ("" not saved yet) */
    int *tools;                     /* each persona's chat: the tools it may use (TOOL_*) */
    SxWidget *tool_btn[4];          /* Web, Pictures, Voice, Thinking: lit when on (for the chat shown) */
    SxWidget *len_drop, *style_drop;    /* the chat's length and style ("Length", "Style": as set) */
    /* where Pictures and Voice are made: here, or one of your other machines (Settings → Machines);
     * shown beside their switch only when there's a choice */
    SxWidget *from_drop[2];
    char from_host[2][9][64];       /* [0] "here", then the machines that have one */
    const char *from_names[2][9];
    char from_label[2][9][80];
    int from_n[2];
    int bar;                        /* the persona bar is open */
    int badge_timer;                /* watching for you to scroll down to the answer, 0 none */
    SxWidget **chats;               /* one per persona, only the chosen one shown */
    Stream *stream;                 /* the answer coming now (one at a time) */
    int stream_of, answer;          /* whose chat it goes into, and which message */
    char stream_id[128];            /* that persona's id (the list can change while it answers) */
    char running[300];              /* the model that answers (llama-server's id, "" none) */
    int thinking;
    int think_gap;                  /* a new round after tools: its thinking apart from the last */
    /* a long chat (longchat.c, as AIcove): its summary kept up before an answer, the meter */
    int keeping;                    /* the older messages being summarised before an answer */
    char saying[200];               /* what it says meanwhile ("" nothing) */
    SxWidget *meter, *summarise;    /* how full the context is; Summarise now */
    char measured_for[400];         /* what the meter shows was measured for ("" again) */
    int measuring;
    char write_note[600];           /* the write being asked about, for the chat's line */
    int n_ctx;                      /* the running model's context (/props; 0 unknown: 8192 is assumed) */
    int look_up;                    /* the last prompt made: its knowledge is looked up (the tools go along) */
    SxWidget *know;                 /* the persona's knowledge: its folder */
    char attach[1100], attach_name[200];    /* a picture to go with the next message ("" none) */
    SxWidget *clip, *attach_lbl;    /* 📎; the line saying which (a click removes it) */
    int choosing;
    /* the models: slynxsys's, in the dropdown; Start / Stop */
    Launcher l[64];
    int nl;
    RemoteItem r[REMOTE_MAX];       /* other machines' models (as they last said), after ours */
    int nr;
    char lnames[64 + REMOTE_MAX][220];
    SxWidget *mdrop, *mbutton;
    int starting;                   /* the one being started (-1 none) */
    int start_next;                 /* start this one once the old one is gone (-1 none) */
    int ticks, timer;               /* the waiting: how long so far, its timer (0 none) */
    int pending;                    /* Send was pressed while the model started: it goes when it runs */
    int answer_model;               /* the model that ran when the answer began (-1 none known) */
    int resume;                     /* a helper (pictures) stopped it: the answer goes on when it runs again */
    SxWidget *grip;                 /* the message field's top edge: dragged, it's as tall as you like */
    SxWidget *log_grip;             /* the strip's top edge: dragged, more or fewer rows */
    int input_h;                    /* the height you dragged it to (0: as its text needs) */
    /* tools during one answer: what the model asked for, what it got, rounds so far */
    char *calls;                    /* the last stream's tool calls (JSON), NULL none */
    SxJson *extra;                  /* this answer's tool messages (sent after the chat), NULL none */
    SxJson *queue;                  /* the calls still to do */
    int qi, rounds, tooling, cancel;
    char *tool_sum;                 /* this answer's older tool rounds, summed up (NULL none) */
    int no_tools;                   /* the context is nearly full: it answers without more tools */
    int painting;                   /* pictures being made (the ring goes purple) */
    int call_paints;                /* the tool call running now is a picture */
} A;

static void show_bar(int open);

/* ---- an icon alone (the general bar): no frame, a soft square under it on hover, a tip ---- */
/* the size buttons draw their icons at (the font's height and 2), so they look the same */
static int icon_px(SxApp *a) { return sx_font_height(a->font) + sx_px(a, 8); }

typedef struct {
    SxWidget base;
    SxImage *im;
    char tip[400];
    char label[48];                 /* its name beside the icon ("" none: the icon alone) */
    int framed;                     /* a button's frame around it (the persona row) */
    int menu;                       /* a word in the menu bar at the top: no icon, filled under the mouse */
} Icon;

#define MENU_ICON 18                /* a menu bar word's icon, px at scale 1 (as slynxsys's sidebar) */
#define MENU_PAD 12                 /* room left and right of a menu bar word, px at scale 1 */

/* the room between an icon and its name, and round them both */
static int icon_gap(SxApp *a) { return sx_px(a, 6); }

static void icon_paint(SxWidget *w, SxCanvas *c)
{
    Icon *i = (Icon *) w;
    SxApp *a = w->win->app;
    if (i->menu) {                  /* the menu bar: the word, filled under the mouse as the theme hovers */
        if (w->hover || w->pressed) {
            XftColor soft;
            sx_color_mix(a, &a->theme.bg, &a->theme.fg, w->pressed ? a->theme.pressed : a->theme.hover, &soft);
            sx_fill(c, &soft, w->x, w->y, w->w, w->h);
            XftColorFree(a->dpy, a->visual, a->cmap, &soft);
        }
        int tx = w->x + sx_px(a, MENU_PAD);
        if (i->im) {                /* its icon in front */
            int isz = sx_px(a, MENU_ICON);
            sx_image_draw(c, i->im, tx, w->y + (w->h - isz) / 2, isz, isz);
            tx += isz + sx_px(a, 8);
        }
        sx_text(c, a->font, &a->theme.fg, tx, w->y + (w->h - sx_font_height(a->font)) / 2, i->label);
        return;
    }
    if (i->framed) {
        XftColor fill;
        sx_color_mix(a, &a->theme.surface, &a->theme.accent, w->pressed ? 30 : w->hover ? 15 : 0, &fill);
        sx_rrect_border(c, &fill, &a->theme.border, w->x, w->y, w->w, w->h, sx_px(a, a->theme.radius),
                        sx_px(a, 1));
        XftColorFree(a->dpy, a->visual, a->cmap, &fill);
    } else if (w->hover || w->pressed) {
        XftColor soft;
        sx_color_mix(a, &a->theme.bg, &a->theme.accent, w->pressed ? 35 : 20, &soft);
        sx_rrect(c, &soft, w->x, w->y, w->w, w->h, sx_px(a, 4));
        XftColorFree(a->dpy, a->visual, a->cmap, &soft);
    }
    int s = icon_px(a);
    if (!*i->label) {
        if (i->im)
            sx_image_draw(c, i->im, w->x + (w->w - s) / 2, w->y + (w->h - s) / 2, s, s);
        return;
    }
    int x = w->x + icon_gap(a);     /* the icon, then its name */
    if (i->im)
        sx_image_draw(c, i->im, x, w->y + (w->h - s) / 2, s, s);
    sx_text(c, a->font, &a->theme.fg, x + s + icon_gap(a), w->y + (w->h - sx_font_height(a->font)) / 2, i->label);
}

static void icon_size(SxWidget *w, int *width, int *height)
{
    SxApp *a = w->win->app;
    Icon *i = (Icon *) w;
    *width = *height = i->framed ? sx_control_height(a) + sx_px(a, 6) : icon_px(a) + sx_px(a, 4);
    if (i->menu) {
        *width = sx_text_width(a, a->font, i->label) + 2 * sx_px(a, MENU_PAD)
                 + (i->im ? sx_px(a, MENU_ICON) + sx_px(a, 8) : 0);
        *height = sx_control_height(a);
        return;
    }
    if (*i->label)
        *width = icon_gap(a) + icon_px(a) + icon_gap(a) + sx_text_width(a, a->font, i->label) + 2 * icon_gap(a);
}

static void icon_motion(SxWidget *w, int x, int y)
{
    (void) x;
    (void) y;
    sx_tip(w, w->x, w->y, w->w, w->h, ((Icon *) w)->tip);
}

static void icon_release(SxWidget *w, int x, int y, int inside)
{
    (void) x;
    (void) y;
    if (inside)
        sx_widget_changed(w);
}

static void icon_destroy(SxWidget *w)
{
    if (((Icon *) w)->im)
        sx_image_free(((Icon *) w)->im);
}

static const SxClass ICON = { .name = "icon", .paint = icon_paint, .size = icon_size, .motion = icon_motion,
                              .release = icon_release, .destroy = icon_destroy };


/* ---- a small button that lights up while it's on (the chat's tools) ---- */
typedef struct {
    SxWidget base;
    char text[40];
    int on;
} Pill;

static void pill_paint(SxWidget *w, SxCanvas *c)
{
    Pill *b = (Pill *) w;
    SxApp *a = w->win->app;
    SxTheme *t = &a->theme;
    int r = w->h / 2;
    if (b->on) {
        sx_rrect(c, &t->accent, w->x, w->y, w->w, w->h, r);
    } else {
        XftColor soft;
        sx_color_mix(a, &t->bg, &t->surface, w->hover ? 100 : 60, &soft);
        sx_rrect_border(c, &soft, &t->border, w->x, w->y, w->w, w->h, r, sx_px(a, 1));
        XftColorFree(a->dpy, a->visual, a->cmap, &soft);
    }
    int tw = sx_text_width(a, a->font_small, b->text);
    sx_text(c, a->font_small, b->on ? &t->accent_text : &t->dim, w->x + (w->w - tw) / 2,
            w->y + (w->h - sx_font_height(a->font_small)) / 2, b->text);
}

static void pill_size(SxWidget *w, int *width, int *height)
{
    SxApp *a = w->win->app;
    *width = sx_text_width(a, a->font_small, ((Pill *) w)->text) + sx_px(a, 24);
    *height = sx_font_height(a->font_small) + sx_px(a, 10);
}

static void pill_release(SxWidget *w, int x, int y, int inside)
{
    (void) x;
    (void) y;
    if (!inside)
        return;
    ((Pill *) w)->on = !((Pill *) w)->on;
    sx_widget_redraw(w);
    sx_widget_changed(w);
}

static const SxClass PILL = { .name = "pill", .paint = pill_paint, .size = pill_size, .release = pill_release };

static SxWidget *pill_new(SxWindow *win, const char *text)
{
    Pill *b = calloc(1, sizeof *b);
    if (!b)
        return NULL;
    b->base.cls = &PILL;
    b->base.visible = 1;
    snprintf(b->text, sizeof b->text, "%s", text);
    sx_window_add(win, &b->base);
    return &b->base;
}

/* ---- the context meter (as AIcove's): a bar, orange from LC_TRIGGER on ---- */
typedef struct {
    SxWidget base;
    int used, n_ctx;
    char tip[700];
    XftColor orange;
    int have_orange;
} Meter;

/* 12345 -> 12.3k, for the context meter */
static void short_n(int n, char *out, size_t len)
{
    if (n >= 1000)
        snprintf(out, len, "%.1fk", n / 1000.0);
    else
        snprintf(out, len, "%d", n);
}

/* 12345 -> 12,345 */
static void commas(int n, char *out, size_t len)
{
    char d[32];
    snprintf(d, sizeof d, "%d", n);
    size_t k = 0, l = strlen(d);
    for (size_t i = 0; i < l && k + 2 < len; i++) {
        out[k++] = d[i];
        if ((l - i - 1) % 3 == 0 && i + 1 < l)
            out[k++] = ',';
    }
    out[k] = 0;
}

static void meter_paint(SxWidget *w, SxCanvas *c)
{
    Meter *m = (Meter *) w;
    SxApp *a = w->win->app;
    SxTheme *t = &a->theme;
    if (!m->have_orange)
        m->have_orange = XftColorAllocName(a->dpy, a->visual, a->cmap, "#d08a20", &m->orange);
    sx_rrect_border(c, &t->surface, &t->border, w->x, w->y, w->w, w->h, sx_px(a, 4), sx_px(a, 1));
    double share = m->n_ctx > 0 ? (double) m->used / m->n_ctx : 0;
    int fw = (int) ((w->w - 2) * (share > 1 ? 1 : share));
    if (fw > 0) {                   /* softer than the accent itself, so the words on it stay readable */
        XftColor fill;
        sx_color_mix(a, &t->surface, share >= LC_TRIGGER && m->have_orange ? &m->orange : &t->accent, 55, &fill);
        sx_rrect(c, &fill, w->x + 1, w->y + 1, fw, w->h - 2, sx_px(a, 3));
        XftColorFree(a->dpy, a->visual, a->cmap, &fill);
    }
    char u[32], n[32], text[120];
    short_n(m->used, u, sizeof u);
    short_n(m->n_ctx, n, sizeof n);
    /* TRANSLATORS: tokens the next message takes; the model's context; the share */
    snprintf(text, sizeof text, _("Context %s of %s (%.0f%%)"), u, n, share * 100);
    int tw = sx_text_width(a, a->font_small, text), th = sx_font_height(a->font_small);
    sx_text(c, a->font_small, &t->fg, w->x + (w->w - tw) / 2, w->y + (w->h - th) / 2, text);
}

static void meter_size(SxWidget *w, int *width, int *height)
{
    *width = sx_px(w->win->app, 230);
    *height = sx_px(w->win->app, 18);
}

static void meter_motion(SxWidget *w, int x, int y)
{
    (void) x;
    (void) y;
    sx_tip(w, w->x, w->y, w->w, w->h, ((Meter *) w)->tip);
}

static void meter_destroy(SxWidget *w)
{
    Meter *m = (Meter *) w;
    if (m->have_orange)
        XftColorFree(w->win->app->dpy, w->win->app->visual, w->win->app->cmap, &m->orange);
}

static const SxClass METER = { .name = "meter", .paint = meter_paint, .size = meter_size, .motion = meter_motion,
                               .destroy = meter_destroy };

static SxWidget *meter_new(SxWindow *win)
{
    Meter *m = calloc(1, sizeof *m);
    if (!m)
        return NULL;
    m->base.cls = &METER;
    sx_window_add(win, &m->base);
    return &m->base;
}

static void meter_set(SxWidget *w, int used, int n_ctx)
{
    Meter *m = (Meter *) w;
    m->used = used;
    m->n_ctx = n_ctx;
    char u[32], n[32];
    commas(used, u, sizeof u);
    commas(n_ctx, n, sizeof n);
    snprintf(m->tip, sizeof m->tip,
             _("The next message takes about %s of the model's %s tokens of context: the persona's prompt, "
               "its memories and tools, and this chat. From %.0f%% on the oldest messages are summarised "
               "(\"So far\" above the chat)."), u, n, LC_TRIGGER * 100);
    sx_widget_redraw(w);
}

static void pill_set(SxWidget *w, int on)
{
    ((Pill *) w)->on = !!on;
    sx_widget_redraw(w);
}

/* ---- the grip on the message field's top edge: drag it up or down ---- */
#include <X11/cursorfont.h>

typedef struct {
    SxWidget base;
    int from_y, from_h;             /* where the drag began (in the window), the height then */
    int strip;                      /* the strip's grip (else the message field's) */
    Cursor arrows;
} Grip;

static void grip_paint(SxWidget *w, SxCanvas *c)
{
    Grip *g = (Grip *) w;
    SxApp *a = w->win->app;
    /* the pointer: ↕ while it's on the grip */
    if (!g->arrows)
        g->arrows = XCreateFontCursor(a->dpy, XC_sb_v_double_arrow);
    if (w->hover || w->pressed)
        XDefineCursor(a->dpy, w->win->win, g->arrows);
    else
        XUndefineCursor(a->dpy, w->win->win);
    int bw = sx_px(a, 36), bh = sx_px(a, 3);       /* a short bar in the middle */
    sx_rrect(c, w->hover || w->pressed ? &a->theme.accent : &a->theme.border, w->x + (w->w - bw) / 2,
             w->y + (w->h - bh) / 2, bw, bh, bh / 2);
}

static void grip_size(SxWidget *w, int *width, int *height)
{
    *width = sx_px(w->win->app, 100);
    *height = sx_px(w->win->app, 8);
}

static void grip_press(SxWidget *w, int x, int y, int button)
{
    (void) x;
    Grip *g = (Grip *) w;
    if (button != 1)
        return;
    g->from_y = w->y + y;
    g->from_h = g->strip ? log_height(A.log) : A.input->h;
}

static void grip_drag(SxWidget *w, int x, int y)
{
    (void) x;
    Grip *g = (Grip *) w;
    int h = g->from_h + (g->from_y - (w->y + y));     /* up: taller */
    if (g->strip)                   /* the strip: in whole rows */
        log_set_rows(A.log, (h + log_row_height(A.log) / 2) / log_row_height(A.log));
    else
        A.input_h = h > sx_px(w->win->app, 40) ? h : sx_px(w->win->app, 40);
    sx_window_relayout(w->win);
}

static void grip_destroy(SxWidget *w)
{
    Grip *g = (Grip *) w;
    if (g->arrows)
        XFreeCursor(w->win->app->dpy, g->arrows);
}

static const SxClass GRIP = { .name = "grip", .paint = grip_paint, .size = grip_size, .press = grip_press,
                              .drag = grip_drag, .destroy = grip_destroy };

static SxWidget *grip_new(SxWindow *win)
{
    Grip *g = calloc(1, sizeof *g);
    if (!g)
        return NULL;
    g->base.cls = &GRIP;
    g->base.visible = 1;
    sx_window_add(win, &g->base);
    return &g->base;
}

static SxWidget *icon_new(SxWindow *win, const char *name, const char *tip)
{
    Icon *i = calloc(1, sizeof *i);
    if (!i)
        return NULL;
    i->base.cls = &ICON;
    i->base.visible = 1;
    i->base.focusable = 0;
    i->im = sx_icon_load(win->app, name, icon_px(win->app));
    snprintf(i->tip, sizeof i->tip, "%s", tip);
    sx_window_add(win, &i->base);
    return &i->base;
}

static SxWidget *icon_button(SxWindow *win, const char *name, const char *tip)
{
    SxWidget *w = icon_new(win, name, tip);
    if (w)
        ((Icon *) w)->framed = 1;
    return w;
}

/* a word in the menu bar at the top, its icon in front (slynx's own, else the icon theme's) */
static SxWidget *menu_item(SxWindow *win, const char *icon, const char *label, const char *tip)
{
    Icon *i = calloc(1, sizeof *i);
    if (!i)
        return NULL;
    i->base.cls = &ICON;
    i->base.visible = 1;
    i->menu = 1;
    i->im = sx_icon_load_ours(win->app, icon, sx_px(win->app, MENU_ICON));
    if (!i->im)
        i->im = sx_icon_load(win->app, icon, sx_px(win->app, MENU_ICON));
    snprintf(i->label, sizeof i->label, "%s", label);
    snprintf(i->tip, sizeof i->tip, "%s", tip);
    sx_window_add(win, &i->base);
    return &i->base;
}

/* the same with its name beside the icon (the persona row) */
static SxWidget *icon_named(SxWidget *w, const char *label)
{
    if (w)
        snprintf(((Icon *) w)->label, sizeof ((Icon *) w)->label, "%s", label);
    return w;
}
static void show_chosen(void);
static void send_message(void);
static void start_answer(void);

/* a line in the strip at the bottom (it may not be there yet while the window is built) */
#define tell(...) do { if (A.log) log_add(A.log, __VA_ARGS__); } while (0)

/* ---- 🎤: hold to talk, let go, the words land in the message field ---- */
static void heard(const char *text, const char *error, void *data);

static void mic_press(SxWidget *w, int x, int y, int button)
{
    (void) x;
    (void) y;
    if (button != 1 || A.mic_on)
        return;
    char msg[300];
    if (!listen_begin(w->win->app, heard, NULL, msg, sizeof msg)) {
        tell("%s", msg);
        return;
    }
    A.mic_on = 1;
    tell("%s", _("Listening … let go when you're done"));
}

static void mic_release(SxWidget *w, int x, int y, int inside)
{
    (void) w;
    (void) x;
    (void) y;
    (void) inside;                  /* let go anywhere: the recording ends */
    if (!A.mic_on)
        return;
    A.mic_on = 0;
    listen_end();
    tell("%s", _("Writing it down …"));
}

static const SxClass MIC = { .name = "mic", .paint = icon_paint, .size = icon_size, .motion = icon_motion,
                             .press = mic_press, .release = mic_release, .destroy = icon_destroy };

/* slynxsys's dialog.c (the persona window) asks for the app this way */
SxApp *sys_app(void) { return A.app; }

static int column_w(void) { return sx_px(A.app, 280); }
static int pad(void) { return sx_px(A.app, A.app->theme.padding > 0 ? A.app->theme.padding : 8); }

/* ---- the header: who, and on what ---- */
/* the dropdown's entries: ours (0 … nl-1), then other machines' (nl …) */
static int n_entries(void) { return A.nl + A.nr; }
static const char *ename(int i) { return i < A.nl ? A.l[i].name : A.r[i - A.nl].name; }
static int is_remote(int i) { return i >= A.nl; }

/* a model runs or is on its way, here or through a tunnel */
static int something_runs(void)
{
    return llama_running(NULL, 0) || remote_tunnel(LLAMA_PORT, NULL, 0, NULL, 0);
}

/* the other machine's model the tunnel brings, -1 none */
static int remote_index(void)
{
    char host[64], id[96];
    if (!remote_tunnel(LLAMA_PORT, host, sizeof host, id, sizeof id))
        return -1;
    for (int i = 0; i < A.nr; i++)
        if (!strcmp(A.r[i].host, host) && !strcmp(A.r[i].id, id))
            return A.nl + i;
    return -1;
}

/* the dropdown's model that runs now (its llama-server process), -1 none */
static int running_index(void)
{
    char file[1100];
    if (!llama_running(file, sizeof file))
        return remote_index();
    for (int i = 0; i < A.nl; i++) {
        char full[1100];
        if (!*A.l[i].model || *A.l[i].host)
            continue;
        llama_file(A.l[i].model, full, sizeof full);
        if (!strcmp(full, file))
            return i;
    }
    return remote_index();
}

static void show_model(void)
{
    char t[700];
    int run = running_index();
    if (*A.saying) {
        snprintf(t, sizeof t, "%s", A.saying);
    } else if (A.stream && A.thinking) {
        snprintf(t, sizeof t, "%s", _("thinking …"));
    } else if (A.start_next >= 0) {
        snprintf(t, sizeof t, _("Switching to %s …"), ename(A.start_next));
    } else if (A.starting >= 0) {
        snprintf(t, sizeof t, _("Starting %s …"), ename(A.starting));
    } else if (!*A.running) {
        if (run >= 0)
            snprintf(t, sizeof t, _("Loading %s …"), ename(run));
        else if (llama_running(NULL, 0))
            snprintf(t, sizeof t, "%s", _("Loading …"));
        else
            snprintf(t, sizeof t, "%s", A.nl ? _("No model runs")
                                              : _("No models (Settings → Models)"));
    } else {
        char m[300];
        if (run >= 0) {
            snprintf(m, sizeof m, "%s", ename(run));
        } else {                    /* not one of slynxsys's: the file's name without .gguf */
            const char *b = strrchr(A.running, '/') ? strrchr(A.running, '/') + 1 : A.running;
            snprintf(m, sizeof m, "%s", b);
            size_t l = strlen(m);
            if (l > 5 && !strcasecmp(m + l - 5, ".gguf"))
                m[l - 5] = 0;
        }
        const Persona *p = A.np && A.chosen ? &A.p[A.cur] : NULL;
        if (p && !persona_likes_model(p, A.running)) {
            /* its models by the names slynxsys shows (a file name when slynxsys doesn't know it) */
            char likes[600] = "", list[512];
            snprintf(list, sizeof list, "%s", p->models);
            for (char *save = NULL, *one = strtok_r(list, ",", &save); one; one = strtok_r(NULL, ",", &save)) {
                sx_trim(one);
                const char *shown = one;
                for (int i = 0; i < A.nl; i++)
                    if (!strcasecmp(A.l[i].id, one))
                        shown = A.l[i].name;
                size_t l = strlen(likes);
                snprintf(likes + l, sizeof likes - l, "%s%s", l ? ", " : "", shown);
            }
            /* TRANSLATORS: the model that runs; the persona's name; the models it likes */
            snprintf(t, sizeof t, _("runs: %s   ·   %s prefers %s"), m, p->name, likes);
        }
        else
            snprintf(t, sizeof t, _("runs: %s"), m);
    }
    sx_label_set(A.model, t);
    /* the portrait's ring: thinking, writing, a model loading, or quiet */
    int state = FACE_QUIET;
    if (A.painting)
        state = FACE_PAINTING;
    else if (A.tooling)
        state = FACE_THINKING;
    else if (A.stream)
        state = A.thinking ? FACE_THINKING : FACE_WRITING;
    else if (A.starting >= 0 || A.start_next >= 0 || (!*A.running && something_runs()))
        state = FACE_LOADING;
    if (A.portrait)
        face_state(A.portrait, state);
}

/* Start, or Stop when the chosen one runs (or is starting) */
static void update_button(void)
{
    int sel = n_entries() ? sx_dropdown_get(A.mdrop) : -1;
    int stop = sel >= 0 && (A.starting == sel || A.start_next == sel || running_index() == sel);
    sx_button_set_text(A.mbutton, stop ? _("Stop") : _("Start"));
    sx_widget_disable(A.mbutton, sel < 0);
    sx_widget_disable(A.mdrop, !n_entries());
    sx_window_relayout(A.win);
}

static void measure(int again);
static void sofar_update(int who);
static void drop_answer(int button, const char *text, int ticked, void *d);
static int index_of(const char *id);

/* llama-server's /props: how big its context is */
static void props_done(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    (void) data;
    SxJson *j = code == 0 ? sx_json_parse(out, (size_t) -1, NULL) : NULL;
    long n = sx_json_int(sx_json_get(sx_json_get(j, "default_generation_settings"), "n_ctx"), 0);
    sx_json_free(j);
    A.n_ctx = n > 0 ? (int) n : 0;
}

static void end_answer(const char *error);
static void next_call(void);

static void models_done(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    (void) data;
    *A.running = 0;
    SxJson *j = code == 0 ? sx_json_parse(out, (size_t) -1, NULL) : NULL;
    SxJson *first = sx_json_at(sx_json_get(j, "data"), 0);
    const char *id = sx_json_str(sx_json_get(first, "id"));
    if (!id)
        id = sx_json_str(sx_json_get(sx_json_at(sx_json_get(j, "models"), 0), "name"));
    if (id)
        snprintf(A.running, sizeof A.running, "%s", id);
    sx_json_free(j);
    static char asked[300];         /* its context: asked once for each model that runs */
    if (strcmp(asked, A.running)) {
        snprintf(asked, sizeof asked, "%s", A.running);
        A.n_ctx = 0;
        if (*A.running) {
            char *argv[] = { "curl", "-s", "--max-time", "2", (char *) ai_url("/props"), NULL };
            sx_run_async(A.app, argv, NULL, NULL, SX_RUN_QUIET, props_done, NULL);
        }
    }
    if (*A.running && A.starting >= 0) {   /* it answers: started */
        tell(_("%s runs"), ename(A.starting));
        A.starting = -1;
    }
    if (*A.running && A.resume && A.starting < 0 && A.start_next < 0) {    /* back: the answer goes on */
        A.resume = 0;
        if (A.cancel)
            end_answer(NULL);
        else
            next_call();
    }
    if (*A.running && A.pending && A.starting < 0 && A.start_next < 0) {
        A.pending = 0;
        send_message();
    }
    show_model();
    update_button();
    measure(0);
}

/* what answers: asked in the background (curl, two seconds at most) */
static void check_model(void)
{
    char *argv[] = { "curl", "-s", "--max-time", "2", (char *) ai_url("/v1/models"), NULL };
    sx_run_async(A.app, argv, NULL, NULL, SX_RUN_QUIET, models_done, NULL);
}

/* slynxsys's models into the dropdown (read anew: they may have changed there) */
/* ---- where pictures and voice are made (the dropdowns beside their switches) ---- */
static const char *const FROM_KEY[2] = { "pictures-from", "voice-from" };
static const char *const PIC_PREFIX[] = { "pictures", "image", "sd-", NULL };
static const char *const VOICE_PREFIX[] = { "voice", "tts", "speech", NULL };

static void load_sources(void)
{
    if (!A.from_drop[0])
        return;
    for (int k = 0; k < 2; k++) {
        char hosts[8][64];
        int nh = remote_helper_hosts(k ? VOICE_PREFIX : PIC_PREFIX, hosts, 8), n = 0, sel = 0;
        const char *want = sx_setting_get("ai", FROM_KEY[k]);
        snprintf(A.from_host[k][n], 64, "here");
        /* TRANSLATORS: where pictures / voice are made: this computer */
        snprintf(A.from_label[k][n], 80, "%s", _("here"));
        A.from_names[k][n] = A.from_label[k][n];
        n++;
        for (int i = 0; i < nh; i++) {
            snprintf(A.from_host[k][n], 64, "%s", hosts[i]);
            snprintf(A.from_label[k][n], 80, "🖥 %s", hosts[i]);
            A.from_names[k][n] = A.from_label[k][n];
            if (want && !strcmp(want, hosts[i]))
                sel = n;
            n++;
        }
        A.from_n[k] = n;
        sx_dropdown_set_items(A.from_drop[k], A.from_names[k], n, sel);
        sx_widget_show(A.from_drop[k], A.np && A.chosen && n > 1);
    }
    sx_window_relayout(A.win);
}

static void from_changed(SxWidget *w, void *d)
{
    int k = (int) (intptr_t) d, i = sx_dropdown_get(w);
    if (i < 0 || i >= A.from_n[k])
        return;
    sx_setting_put("ai", FROM_KEY[k], A.from_host[k][i]);
    sx_settings_save(A.app, "ai");
    tell(k ? _("Voice: from %s now") : _("Pictures: made %s now"),
         i ? A.from_label[k][i] : _("here"));
}

static void load_models(void)
{
    char was[160] = "";             /* the one chosen: "id" here, "host/id" another machine's */
    int cur = n_entries() ? sx_dropdown_get(A.mdrop) : -1;
    if (cur >= 0 && cur < A.nl)
        snprintf(was, sizeof was, "%s", A.l[cur].id);
    else if (cur >= A.nl && cur < n_entries())
        snprintf(was, sizeof was, "%s/%s", A.r[cur - A.nl].host, A.r[cur - A.nl].id);
    if (A.starting >= 0 || A.start_next >= 0)
        return;                     /* not while one is starting: the indexes must stay */
    A.nl = llama_launchers_load(A.l, 64);
    RemoteItem all[REMOTE_MAX];
    int na = remote_known(all, REMOTE_MAX);
    A.nr = 0;
    for (int i = 0; i < na; i++)    /* the other machines' models (their helpers go elsewhere) */
        if (all[i].kind == RK_MODEL && all[i].present)
            A.r[A.nr++] = all[i];
    const char *names[64 + REMOTE_MAX];
    int sel = 0;
    for (int i = 0; i < A.nl; i++) {        /* ours, 👁 when it has eyes */
        const Launcher *l = &A.l[i];
        if (*l->host)
            /* TRANSLATORS: a model; the machine it runs on */
            snprintf(A.lnames[i], sizeof A.lnames[i], _("%s (on %s)"), l->name, l->host);
        else if (!l->present)
            snprintf(A.lnames[i], sizeof A.lnames[i], _("%s (its file is missing)"), l->name);
        else
            snprintf(A.lnames[i], sizeof A.lnames[i], "%s%s", l->name, *l->eyes ? "  👁" : "");
        names[i] = A.lnames[i];
        if (*was && !strcmp(l->id, was))
            sel = i;
    }
    for (int i = 0; i < A.nr; i++) {        /* the other machines': 🖥 and its name, as AIcove */
        const RemoteItem *r = &A.r[i];
        char *line = A.lnames[A.nl + i];
        snprintf(line, sizeof A.lnames[0], "%s%s  🖥 %s%s", r->name, r->eyes ? "  👁" : "", r->host,
                 remote_available(r->host) ? "" : _(" (unavailable)"));
        names[A.nl + i] = line;
        char key[160];
        snprintf(key, sizeof key, "%s/%s", r->host, r->id);
        if (*was && !strcmp(key, was))
            sel = A.nl + i;
    }
    sx_dropdown_set_items(A.mdrop, names, n_entries(), n_entries() ? sel : -1);
    load_sources();                 /* the other machines answered: their image servers and voices too */
}

/* the other machines asked again, in the background; the list follows when they've answered */
static void machine_answered(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    char *host = data;
    int was = remote_available(host), ok = remote_store(host, code, out);
    if (ok != was)
        tell(ok ? _("%s is available") : _("%s is unavailable"), host);
    free(host);
    load_models();
    update_button();
}

static void ask_machines(void)
{
    char hosts[16][64];
    int n = remote_machines(hosts, 16);
    for (int i = 0; i < n; i++) {
        char *argv[8], buf[1024], *host = strdup(hosts[i]);
        remote_ask_argv(hosts[i], argv, buf, sizeof buf);
        if (host && sx_run_async(A.app, argv, NULL, NULL, SX_RUN_STDERR, machine_answered, host) < 0)
            free(host);
    }
}

/* the persona's own model chosen (the first of its models: that slynxsys has), else what runs */
static void choose_for_persona(void)
{
    if (!n_entries() || A.starting >= 0 || A.start_next >= 0)
        return;
    if (A.np && A.chosen && *A.p[A.cur].models) {
        char list[512];
        snprintf(list, sizeof list, "%s", A.p[A.cur].models);
        for (char *save = NULL, *one = strtok_r(list, ",", &save); one; one = strtok_r(NULL, ",", &save)) {
            sx_trim(one);
            for (int i = 0; i < A.nl; i++)
                if (!strcasecmp(A.l[i].id, one)) {
                    sx_dropdown_set(A.mdrop, i);
                    return;
                }
        }
    }
    int run = running_index();
    if (run >= 0)
        sx_dropdown_set(A.mdrop, run);
}

static void note(const char *text)
{
    if (A.np && A.chosen)
        chat_add(A.chats[A.cur], CHAT_NOTE, text);
    tell("%s", text);
}

/* the waiting, every half second: the old one gone (then the new one starts), the new one answering */
static void wait_tick(SxApp *app, void *data);

static void wait_again(int ms)
{
    if (A.timer)
        sx_after_cancel(A.app, A.timer);
    A.timer = sx_after(A.app, ms, wait_tick, NULL);
}

static void start_now(int i)
{
    char msg[700];
    int ok;
    if (is_remote(i)) {             /* there, then the tunnel here (whatever ran here goes first) */
        tell(_("Starting %s on %s …"), ename(i), A.r[i - A.nl].host);
        ok = remote_start(&A.r[i - A.nl], msg, sizeof msg);
    } else {
        ok = llama_start(&A.l[i], msg, sizeof msg);
    }
    if (ok) {
        A.starting = i;
        A.ticks = 0;
        if (A.log && !is_remote(i))
            log_restart(A.log);     /* its log begins anew */
        tell(_("Starting %s"), ename(i));
        wait_again(1000);
    } else {
        note(msg);
    }
}

static void wait_tick(SxApp *app, void *data)
{
    (void) app;
    (void) data;
    A.timer = 0;
    A.ticks++;
    if (A.start_next >= 0) {
        if (llama_running(NULL, 0)) {
            if (A.ticks < 40) {     /* 20 s */
                wait_again(500);
            } else {
                note(_("The running model doesn't stop."));
                A.start_next = -1;
            }
        } else {
            int i = A.start_next;
            A.start_next = -1;
            start_now(i);
        }
    } else if (A.starting >= 0) {
        if (!something_runs()) {      /* it ended while loading */
            char m[600];
            snprintf(m, sizeof m, _("%s stopped while starting (~/.cache/slynx/llama-server.log)"),
                     ename(A.starting));
            note(m);
            A.starting = -1;
            A.pending = 0;
            if (A.resume) {         /* the answer it was coming back for ends here */
                A.resume = 0;
                A.tooling = 0;
                end_answer(NULL);
            }
        } else if (A.ticks < 1200) {        /* asked until it answers (10 minutes at most) */
            check_model();
            wait_again(A.ticks < 20 ? 1000 : 3000);
        } else {
            A.starting = -1;
            if (A.resume) {
                A.resume = 0;
                A.tooling = 0;
                end_answer(_("No model answers."));
            }
        }
    } else if (A.pending) {         /* a message waits for a model that loads (started elsewhere) */
        if (A.ticks < 600 && something_runs()) {
            check_model();
            wait_again(1000);
        } else {
            A.pending = 0;
            note(_("No model runs."));
        }
    }
    show_model();
    update_button();
}

/* the chosen model started (another one that runs is stopped first); 0: it can't be (msg says) */
static int start_model(int sel)
{
    char msg[700];
    if (is_remote(sel)) {           /* another machine's: remote_start puts away whatever runs here */
        start_now(sel);
        if (A.starting != sel)
            return 0;
        show_bar(0);
        return 1;
    }
    if (*A.l[sel].host) {
        snprintf(msg, sizeof msg, _("%s runs on %s"), A.l[sel].name, A.l[sel].host);
        note(msg);
        return 0;
    }
    if (remote_tunnel(LLAMA_PORT, NULL, 0, NULL, 0)) {     /* another machine's runs: it goes first */
        remote_stop_port(LLAMA_PORT, msg, sizeof msg);
        tell("%s", msg);
    }
    if (llama_running(NULL, 0)) {   /* another one runs: it goes first (one port, one model) */
        if (!llama_stop(msg, sizeof msg)) {
            note(msg);
            return 0;
        }
        *A.running = 0;
        A.starting = -1;
        A.start_next = sel;
        tell(_("Stopping the running model for %s"), ename(sel));
        A.ticks = 0;
        wait_again(500);
    } else {
        start_now(sel);
        if (A.starting != sel)
            return 0;
    }
    show_bar(0);                    /* a model starts: the chat gets the room */
    return 1;
}

/* the persona's model: runs (1), is on its way (1), or can't (0) */
static int model_wanted(void)
{
    int sel = n_entries() ? sx_dropdown_get(A.mdrop) : -1;
    if (sel < 0)
        return 0;
    if (A.starting == sel || A.start_next == sel)
        return 1;
    if (running_index() == sel)
        return 1;
    int ok = start_model(sel);
    show_model();
    update_button();
    return ok;
}

static void mbutton_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    int sel = n_entries() ? sx_dropdown_get(A.mdrop) : -1;
    if (sel < 0)
        return;
    char msg[700];
    if (A.starting == sel || A.start_next == sel || running_index() == sel) {     /* Stop */
        tell(_("Stopping %s"), ename(sel));
        A.start_next = -1;
        A.starting = -1;
        A.pending = 0;
        if (remote_tunnel(LLAMA_PORT, NULL, 0, NULL, 0))     /* there, and the tunnel here */
            remote_stop_port(LLAMA_PORT, msg, sizeof msg);
        else if (!llama_stop(msg, sizeof msg))
            note(msg);
        *A.running = 0;
        A.ticks = 0;
        wait_again(500);
    } else {
        start_model(sel);
    }
    show_model();
    update_button();
}

/* typing: the persona's model starts (the first key is enough) */
/* something starts working (a key typed, Send, Start, a picture): the bar closes, the chat gets the room */
static void close_bar(void)
{
    if (A.bar && A.np && A.chosen)
        show_bar(0);
}

static void input_changed(SxWidget *w, void *d)
{
    (void) d;
    static int was = 1;             /* its rows: a new count lays the window out again (it grows) */
    int rows = sx_textbox_rows_for(w, w->w);
    if (rows != was) {
        was = rows;
        sx_window_relayout(A.win);
    }
    if (!A.np || !A.chosen || !*sx_textbox_get(w))
        return;
    close_bar();
    if (A.stream)
        return;
    model_wanted();
}

/* the words heard: after what's in the field already, the cursor at their end; like typing, they
 * start the persona's model. Never sent by themselves: you read them first. */
static void heard(const char *text, const char *error, void *data)
{
    (void) data;
    if (!text) {
        tell("%s", error ? error : _("Nothing heard."));
        return;
    }
    const char *now = sx_textbox_get(A.input);
    size_t n = strlen(now), tl = strlen(text);
    char *all = malloc(n + tl + 2);
    if (!all)
        return;
    int gap = n && now[n - 1] != ' ' && now[n - 1] != '\n';
    snprintf(all, n + tl + 2, "%s%s%s", now, gap ? " " : "", text);
    sx_textbox_set(A.input, all);
    free(all);
    sx_textbox_cursor_end(A.input);
    sx_window_focus(A.win, A.input);
    tell("%s", _("Heard: in the field, Send when it's right"));
    if (A.np && A.chosen) {
        close_bar();
        if (!A.stream)
            model_wanted();
    }
    sx_window_relayout(A.win);
}

static void mdrop_changed(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    update_button();
}

/* ---- sending, and the answer as it comes ---- */
static void set_busy(int busy)
{
    sx_button_set_text(A.send, busy ? _("Stop") : _("Send"));
    show_model();                   /* the ring */
    measure(0);                     /* hidden while busy */
    sx_window_relayout(A.win);
}

/* ↓ on the portrait: an answer finished further down than you are; it goes once you're there */
static void badge_watch(SxApp *app, void *data)
{
    (void) app;
    (void) data;
    A.badge_timer = 0;
    if (!A.np || chat_at_end(A.chats[A.cur])) {
        face_badge(A.portrait, 0);
        return;
    }
    A.badge_timer = sx_after(A.app, 300, badge_watch, NULL);
}

static void badge_off(void)
{
    face_badge(A.portrait, 0);
    if (A.badge_timer)
        sx_after_cancel(A.app, A.badge_timer);
    A.badge_timer = 0;
}

static void portrait_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (A.np)
        chat_to_end(A.chats[A.cur]);
    badge_off();
}

static void on_piece(const char *text, void *data)
{
    (void) data;
    if (A.thinking) {
        A.thinking = 0;
        show_model();
    }
    if (!*chat_text(A.chats[A.stream_of], A.answer))     /* no empty lines before the answer */
        while (*text == '\n')
            text++;
    chat_append(A.chats[A.stream_of], A.answer, text);
}

static void on_thinking(const char *words, void *data)
{
    (void) data;
    if (words && *words) {          /* its words into the answer's fold */
        SxWidget *chat = A.chats[A.stream_of];
        if (A.think_gap && *chat_think(chat, A.answer))
            chat_think_add(chat, A.answer, "\n\n");
        A.think_gap = 0;
        chat_think_add(chat, A.answer, words);
    }
    if (!A.thinking) {
        A.thinking = 1;
        show_model();
    }
}

static void end_answer(const char *error);
static void speak(int who, SxWidget *chat, int i);
static void tool_round(void);

static void on_tool_calls(const char *calls, void *data)
{
    (void) data;
    free(A.calls);
    A.calls = strdup(calls);
}

static void on_done(const char *error, void *data)
{
    (void) data;
    A.stream = NULL;
    A.thinking = 0;
    if (!error && A.calls && !A.no_tools && !A.cancel) {     /* it asked for tools: they first */
        tool_round();
        return;
    }
    end_answer(error);
}

/* the answer is over: tidy up, save, Send again */
static void end_answer(const char *error)
{
    SxWidget *chat = A.chats[A.stream_of];
    free(A.calls);
    A.calls = NULL;
    sx_json_free(A.extra);
    A.extra = NULL;
    sx_json_free(A.queue);
    A.queue = NULL;
    A.rounds = A.tooling = A.cancel = A.no_tools = 0;
    free(A.tool_sum);
    A.tool_sum = NULL;
    int empty = A.answer < chat_count(chat) && !*chat_text(chat, A.answer);
    if (empty && *chat_think(chat, A.answer)) {    /* only thinking came: it stays, answer again under it */
        if (!error)
            error = _("Stopped.");
    } else if (empty) {             /* nothing came: no empty bubble left behind */
        chat_remove(chat, A.answer);
        /* and your words back into the field (when it's free), not left in the chat: sent again
         * they'd make two of yours in a row, which some models (Gemma) refuse */
        int you = A.answer - 1;
        if (chat_who(chat, you) == CHAT_YOU && A.stream_of == A.cur && !*sx_textbox_get(A.input)) {
            sx_textbox_set(A.input, chat_text(chat, you));
            sx_textbox_cursor_end(A.input);
            chat_remove(chat, you);
        }
    }
    if (error) {
        chat_add(chat, CHAT_NOTE, error);
        tell("%s", error);
    }
    llama_used();                   /* and from the end of the answer */
    if (A.stream_of >= 0 && A.stream_of < A.np)    /* the chat as it is now into its file */
        history_save(&A.p[A.stream_of], A.files[A.stream_of], chat, A.tools[A.stream_of]);
    if (!error && A.stream_of == A.cur && !chat_at_end(chat)) {     /* you had scrolled up */
        face_badge(A.portrait, 1);
        if (!A.badge_timer)
            A.badge_timer = sx_after(A.app, 300, badge_watch, NULL);
    }
    /* Voice on: the answer read aloud by itself */
    if (!error && A.stream_of >= 0 && A.stream_of < A.np && (A.tools[A.stream_of] & TOOL_VOICE) &&
        *A.p[A.stream_of].voice && A.answer < chat_count(chat) && chat_who(chat, A.answer) == CHAT_MODEL &&
        *chat_text(chat, A.answer))
        speak(A.stream_of, chat, A.answer);
    show_chosen();
    set_busy(0);
    check_model();
}

/* ---- read aloud (🔊, or by itself with Voice on): one at a time ---- */
static struct {
    SxWidget *chat;                 /* the message being made or spoken, NULL none */
    int i;
    int token;                      /* which time: an old one's end changes nothing */
} SPEAK;

static void speak_off(void)
{
    if (SPEAK.chat)
        chat_unmark(SPEAK.chat, SPEAK.i, CHAT_A_LISTEN);
    SPEAK.chat = NULL;
    SPEAK.token++;
}

static void speak_end(void *data)
{
    if ((int) (intptr_t) data == SPEAK.token)
        speak_off();
}

static void spoken(const char *file, const char *why, void *data)
{
    int token = (int) (intptr_t) data;
    if (token != SPEAK.token)       /* stopped, or another one since: the sound stays for later */
        return;
    if (!file) {
        tell("%s", why ? why : _("No voice."));
        speak_off();
        return;
    }
    if (!voice_play(A.app, file, speak_end, (void *) (intptr_t) token)) {
        tell("%s", _("Nothing to play it with (mpv, ffplay)."));
        speak_off();
    }
}

static void speak(int who, SxWidget *chat, int i)
{
    if (SPEAK.chat == chat && SPEAK.i == i) {      /* again on the same one: stop */
        voice_stop();
        speak_off();
        return;
    }
    voice_stop();
    speak_off();
    SPEAK.chat = chat;
    SPEAK.i = i;
    chat_mark(chat, i, CHAT_A_LISTEN);
    char have[1400];
    if (!voice_said(A.p[who].dir, A.p[who].voice, chat_text(chat, i), have, sizeof have))
        tell(_("%s: the voice is being made …"), A.p[who].name);
    voice_say(A.app, A.p[who].dir, A.p[who].voice, chat_text(chat, i), spoken, (void *) (intptr_t) SPEAK.token);
}

/* ---- Remember (right-click a message): its words a line of one of the persona's memories ---- */
static void remember(SxWidget *w, int i, int which, void *data)
{
    (void) data;
    int who = -1;
    for (int k = 0; k < A.np; k++)
        if (A.chats[k] == w)
            who = k;
    if (who < 0 || i < 0 || i >= chat_count(w) || which < 0 || which >= N_MEMORY)
        return;
    char *text = md_plain(chat_text(w, i));      /* the words, without markdown's marks */
    if (!text || !*text) {
        free(text);
        return;
    }
    char *old = persona_memory_read(&A.p[who], which);
    size_t ol = old ? strlen(old) : 0, n = ol + strlen(text) + 4;
    char *all = malloc(n);
    if (!all) {
        free(old);
        free(text);
        return;
    }
    snprintf(all, n, "%s", old ? old : "");
    while (ol && (all[ol - 1] == '\n' || all[ol - 1] == ' '))
        all[--ol] = 0;
    if (ol)
        all[ol++] = '\n';
    for (const char *t = text; *t; t++)         /* one memory, one line */
        if (*t != '\n' || (ol && all[ol - 1] != ' '))
            all[ol++] = *t == '\n' ? ' ' : *t;
    while (ol && all[ol - 1] == ' ')
        ol--;
    all[ol++] = '\n';
    all[ol] = 0;
    if (persona_memory_write(&A.p[who], which, all) == 0)
        tell(_("Remembered: %s"), _(MEMORY_NAMES[which]));
    else
        tell("%s", _("Couldn't write the memory."));
    free(all);
    free(old);
    free(text);
}

/* ---- the icons under messages ---- */
typedef struct {
    SysDialog *d;
    SxWidget *text;
    int who, i;                     /* the persona, the message */
} EditMsg;

static void edit_msg_save(SxWidget *w, void *data)
{
    (void) w;
    EditMsg *e = sys_dialog_data(data);
    if (e->i == -1 && e->who < A.np) {         /* the summary */
        char *t = strdup(sx_textbox_get(e->text));
        if (t && *sx_trim(t)) {
            lc_set_text(A.chats[e->who], t);
            history_save(&A.p[e->who], A.files[e->who], A.chats[e->who], A.tools[e->who]);
            sofar_update(e->who);
            measure(1);
        }
        free(t);
    } else if (e->who < A.np && e->i < chat_count(A.chats[e->who])) {
        chat_set(A.chats[e->who], e->i, sx_textbox_get(e->text));
        history_save(&A.p[e->who], A.files[e->who], A.chats[e->who], A.tools[e->who]);
        sofar_update(e->who);       /* a covered message changed: the summary goes */
        measure(0);
        tell("%s", _("Message changed"));
    }
    sys_dialog_close(e->d);
}

static void edit_msg_gone(SysDialog *d, void *data)
{
    (void) d;
    free(data);
}

/* a line into a file of the persona's folder (best-of.txt, ratings.txt) */
static void persona_note(int who, const char *file, const char *text)
{
    char path[1300];
    snprintf(path, sizeof path, "%s/%s", A.p[who].dir, file);
    FILE *f = fopen(path, "ae");
    if (f) {
        fputs(text, f);
        fclose(f);
    }
}

static void msg_action(SxWidget *w, int i, int action, void *data)
{
    (void) data;
    int who = -1;
    for (int k = 0; k < A.np; k++)
        if (A.chats[k] == w)
            who = k;
    if (who >= 0 && i == -1) {      /* the summary's box: edit · drop */
        const char *sum;
        if (!lc_current(w, &sum) || ((A.stream || A.keeping) && A.stream_of == who))
            return;
        if (action == CHAT_A_EDIT) {
            EditMsg *e = calloc(1, sizeof *e);
            if (!e)
                return;
            e->who = who;
            e->i = -1;
            e->d = sys_dialog_new(N_("Edit the summary"), NULL, 640, 420, edit_msg_gone, e);
            if (!e->d) {
                free(e);
                return;
            }
            SysForm *f = sys_dialog_form(e->d);
            form_full_width(f);
            e->text = sx_textbox_new(form_window(f), sum, 12);
            sx_textbox_wrap(e->text, 1);
            form_tall(f, e->text, 300);
            sys_dialog_button(e->d, N_("Save"), SX_BUTTON_ACCENT, edit_msg_save);
            sys_dialog_ready(e->d);
        } else if (action == CHAT_A_DELETE) {
            static const char *const B[] = { N_("Cancel"), N_("Drop") };
            const char *b[2] = { _(B[0]), _(B[1]) };
            SxAskOpts o = { .danger = 1 };
            char *id = strdup(A.p[who].id);
            if (id)
                sx_ask_full(A.app, A.win, _("Drop the summary"),
                            _("Drop the summary? The persona sees the whole chat again; if it is too long for "
                              "the model, the next message makes a new summary."), b, 2, &o, drop_answer, id);
        }
        return;
    }
    if (who < 0 || i < 0 || i >= chat_count(w))
        return;
    const char *text = chat_text(w, i);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char date[32];
    strftime(date, sizeof date, "%Y-%m-%d", &tm);
    if (action == CHAT_A_COPY) {
        sx_clip_set(A.app, text, 0);
        tell("%s", _("Copied"));
    } else if (action == CHAT_A_EDIT) {
        EditMsg *e = calloc(1, sizeof *e);
        if (!e)
            return;
        e->who = who;
        e->i = i;
        e->d = sys_dialog_new(N_("Message"), NULL, 640, 420, edit_msg_gone, e);
        if (!e->d) {
            free(e);
            return;
        }
        SysForm *f = sys_dialog_form(e->d);
        form_full_width(f);
        e->text = sx_textbox_new(form_window(f), text, 12);
        sx_textbox_wrap(e->text, 1);
        form_tall(f, e->text, 300);
        sys_dialog_button(e->d, N_("Save"), SX_BUTTON_ACCENT, edit_msg_save);
        sys_dialog_ready(e->d);
    } else if (action == CHAT_A_DELETE) {
        if ((A.stream || A.keeping) && A.stream_of == who)
            return;
        chat_remove(w, i);
        history_save(&A.p[who], A.files[who], w, A.tools[who]);
        show_chosen();              /* a covered message gone: the summary goes (sofar_update) */
    } else if (action == CHAT_A_AGAIN) {    /* this answer and what came after go; it answers anew */
        if (A.stream || A.tooling || A.resume || who != A.cur) {
            tell("%s", _("Stop the answer first."));
            return;
        }
        if (chat_who(w, i) == CHAT_YOU)     /* your message nobody answered: answered now */
            i++;
        while (chat_count(w) > i)
            chat_remove(w, chat_count(w) - 1);
        history_save(&A.p[who], A.files[who], w, A.tools[who]);
        start_answer();
    } else if (action == CHAT_A_UP || action == CHAT_A_DOWN) {
        char line[500];             /* counted per model (for later: which model suits it best) */
        snprintf(line, sizeof line, "%s %s %s\n", date, *A.running ? A.running : "?",
                 action == CHAT_A_UP ? "up" : "down");
        persona_note(who, "ratings.txt", line);
        chat_mark(w, i, action);
    } else if (action == CHAT_A_STAR) {     /* kept: into the persona's best of */
        size_t n = strlen(text) + 64;
        char *keep = malloc(n);
        if (keep) {
            snprintf(keep, n, "--- %s\n%s\n\n", date, text);
            persona_note(who, "best-of.txt", keep);
            free(keep);
        }
        chat_mark(w, i, action);
        tell("%s", _("Kept in best-of.txt"));
    } else if (action == CHAT_A_LISTEN) {
        speak(who, w, i);
    }
}

/* ---- a picture's window (the icon at its corner): made again, the new one into its chat ---- */
static void picture_busy(int on)
{
    if (on)
        close_bar();
    A.painting += on ? 1 : -1;
    if (A.painting < 0)
        A.painting = 0;
    show_model();                   /* the portrait's ring: purple while it paints */
}

static void picture_made(const char *dir, const char *picture, const char *why, void *data)
{
    (void) data;
    if (!picture) {
        tell("%s", why ? why : _("No picture."));
        return;
    }
    for (int i = 0; i < A.np; i++)
        if (!strcmp(A.p[i].dir, dir)) {
            chat_add(A.chats[i], CHAT_PICTURE, picture);
            chat_to_end(A.chats[i]);
            history_save(&A.p[i], A.files[i], A.chats[i], A.tools[i]);
            tell(_("Picture: %s"), picture);
            return;
        }
}

static void picture_icon(SxWidget *w, const char *picture, void *data)
{
    (void) data;
    for (int i = 0; i < A.np; i++)
        if (A.chats[i] == w) {
            picwin_open(A.p[i].dir, A.p[i].lora, picture, picture_made, picture_busy, NULL);
            return;
        }
}

/* ---- tools during an answer ---- */
static char *request_for(int who);
static void next_call(void);
static void fit_then_send(void);
static void on_stats(int tokens, double per_second, int used, void *data);

static void tool_done(char *result, const char *note, const char *picture, void *data)
{
    (void) data;
    SxWidget *chat = A.chats[A.stream_of];
    if (note && *note) {
        chat_add(chat, CHAT_INFO, note);
        tell("%s", note);
    }
    if (A.call_paints) {            /* done painting, made or not */
        A.call_paints = 0;
        picture_busy(0);
    }
    if (picture) {                  /* shown, and kept with the chat */
        chat_add(chat, CHAT_PICTURE, picture);
        chat_to_end(chat);
        tell(_("Picture: %s"), picture);
    }
    SxJson *call = sx_json_at(A.queue, A.qi), *m = sx_json_new_object();
    sx_json_set(m, "role", sx_json_new_string("tool"));
    sx_json_set(m, "tool_call_id", sx_json_new_string(sx_json_str(sx_json_get(call, "id")) ?: "call"));
    sx_json_set(m, "content", sx_json_new_string(result ? result : ""));
    sx_json_push(A.extra, m);
    free(result);
    A.qi++;
    next_call();
}

/* your answer to a write: done (or not), then on with the tools */
static void write_answer(int button, const char *text, int ticked, void *d)
{
    (void) text;
    (void) ticked;
    tool_done(files_commit(d, button == 1), A.write_note, NULL, NULL);
}

/* the command in the chat's line didn't run (refused, or your no) */
static void not_run_note(void)
{
    size_t l = strlen(A.write_note);
    snprintf(A.write_note + l, sizeof A.write_note - l, " %s", _("(not run)"));
}

/* a machine tool is back (looking, or a command after your answer) */
static void machine_done(char *result, void *data)
{
    (void) data;
    tool_done(result, A.write_note, NULL, NULL);
}

/* your answer to a command on a machine (Stop meanwhile: no) */
static void run_answer(int button, const char *text, int ticked, void *d)
{
    (void) text;
    (void) ticked;
    int yes = button == 1 && !A.cancel;
    if (!yes)                       /* the chat's line says so */
        not_run_note();
    machines_go(A.app, d, yes, machine_done, NULL);
}

/* the next tool, or (all done) the model again with what they gave */
static void next_call(void)
{
    if (A.cancel) {
        end_answer(NULL);
        return;
    }
    if (A.qi < (int) sx_json_len(A.queue)) {
        SxJson *fn = sx_json_get(sx_json_at(A.queue, A.qi), "function");
        const char *name = sx_json_str(sx_json_get(fn, "name")), *args = sx_json_str(sx_json_get(fn, "arguments"));
        if (files_is_tool(name)) {          /* this machine's files: reading at once, writing after your yes */
            const char *a = args ? args : "{}";
            char *note = files_describe(name, a);
            if (files_is_write(name)) {
                char *answer, *title, *message;
                FilesWrite *fw = files_prepare(&A.p[A.stream_of], name, a, &answer, &title, &message);
                if (!fw) {
                    tool_done(answer, note, NULL, NULL);
                    free(note);
                    return;
                }
                snprintf(A.write_note, sizeof A.write_note, "%s", note);
                free(note);
                static const char *const B[] = { N_("No"), N_("Yes, write it") };
                const char *b[2] = { _(B[0]), _(B[1]) };
                SxAskOpts o = { 0 };
                sx_ask_full(A.app, A.win, title, message, b, 2, &o, write_answer, fw);
                free(title);
                free(message);
                return;
            }
            tool_done(files_run(&A.p[A.stream_of], name, a), note, NULL, NULL);
            free(note);
            return;
        }
        if (machines_is_tool(name)) {       /* its machines: looking in the background, a command after your yes */
            const char *a = args ? args : "{}";
            char *note = machines_describe(name, a);
            snprintf(A.write_note, sizeof A.write_note, "%s", note);
            free(note);
            if (machines_is_run(name)) {
                char *answer, *title, *message;
                MachinesRun *mr = machines_prepare(&A.p[A.stream_of], a, &answer, &title, &message);
                if (!mr) {
                    not_run_note();
                    tool_done(answer, A.write_note, NULL, NULL);
                    return;
                }
                static const char *const B[] = { N_("No"), N_("Yes, run it") };
                const char *b[2] = { _(B[0]), _(B[1]) };
                SxAskOpts o = { 0 };
                sx_ask_full(A.app, A.win, title, message, b, 2, &o, run_answer, mr);
                free(title);
                free(message);
                return;
            }
            machines_look(A.app, &A.p[A.stream_of], name, a, machine_done, NULL);
            return;
        }
        if (knowledge_is_tool(name)) {      /* its knowledge: here, at once */
            char *result = knowledge_run(&A.p[A.stream_of], name, args ? args : "{}");
            char *note = knowledge_describe(name, args ? args : "{}");
            tool_done(result, note, NULL, NULL);
            free(note);
            return;
        }
        A.call_paints = name && !strcmp(name, "make_picture");
        if (A.call_paints)
            picture_busy(1);
        aitools_run(A.app, A.p[A.stream_of].dir, A.p[A.stream_of].lora, name ? name : "", args ? args : "{}",
                    tool_done, NULL);
        return;
    }
    if (!something_runs() && A.answer_model >= 0) {    /* a helper put the model away (one GPU): back first */
        A.resume = 1;
        tell(_("Starting %s again for the answer"), ename(A.answer_model));
        if (!start_model(A.answer_model)) {
            A.resume = 0;
            A.tooling = 0;
            end_answer(_("No model answers."));
        }
        show_model();
        update_button();
        return;
    }
    sx_json_free(A.queue);
    A.queue = NULL;
    fit_then_send();
}

/* ---- one answer's tools in the context: no fixed number of rounds. Past LC_TRIGGER the older
 * rounds are summed up (longchat's way, the newest round stays word for word); past LC_LAST with
 * nothing left to sum up, it answers with what it has (a round without tools) ---- */
static void send_now(void)
{
    A.tooling = 0;
    char *req = request_for(A.stream_of);
    static const StreamCalls calls = { on_piece, on_thinking, on_done, on_stats, on_tool_calls, NULL };
    A.stream = req ? stream_start(A.app, req, &calls) : NULL;
    free(req);
    if (!A.stream) {
        end_answer(_("No model answers."));
        return;
    }
    show_model();
}

/* where the newest round starts in A.extra (its assistant message), 0 when there's only one */
static int newest_round(void)
{
    int at = 0;
    for (int i = 0; A.extra && i < (int) sx_json_len(A.extra); i++)
        if (sx_json_get(sx_json_at(A.extra, (size_t) i), "tool_calls"))
            at = i;
    return at;
}

static int FIT_USED, FIT_CTX;       /* the last count: tokens, the context */

static void too_full(void)          /* nothing (more) to sum up and nearly full: one round without tools */
{
    char note[200];
    A.no_tools = 1;
    snprintf(note, sizeof note, _("Context %d%% full: it answers with what it has"), FIT_USED * 100 / FIT_CTX);
    chat_add(A.chats[A.stream_of], CHAT_INFO, note);
    tell("%s", note);
    send_now();
}

static void summed_up(char *summary, const char *why, void *data)
{
    (void) data;
    if (A.cancel) {
        free(summary);
        end_answer(NULL);
        return;
    }
    if (!summary) {                 /* couldn't: as it is, or without tools when nearly full */
        tell(_("Couldn't sum up the tools: %s"), why ? why : "");
        if (FIT_USED > LC_LAST * FIT_CTX)
            too_full();
        else
            send_now();
        return;
    }
    free(A.tool_sum);
    A.tool_sum = summary;
    int from = newest_round();      /* the older rounds out (whole: calls with their answers) */
    SxJson *kept = sx_json_new_array();
    for (int i = from; i < (int) sx_json_len(A.extra); i++) {
        char *t = sx_json_write(sx_json_at(A.extra, (size_t) i), 0);
        sx_json_push(kept, t ? sx_json_parse(t, (size_t) -1, NULL) : sx_json_new_object());
        free(t);
    }
    sx_json_free(A.extra);
    A.extra = kept;
    char note[200];
    snprintf(note, sizeof note, _("Tools so far summed up (%d%% full)"), FIT_USED * 100 / FIT_CTX);
    chat_add(A.chats[A.stream_of], CHAT_INFO, note);
    tell("%s", note);
    fit_then_send();                /* counted again: still too full, then without tools */
}

static void fitted(int tokens, int n_ctx, void *data)
{
    (void) data;
    if (A.cancel) {
        end_answer(NULL);
        return;
    }
    if (tokens < 0 || n_ctx <= 0 || tokens <= LC_TRIGGER * n_ctx) {     /* fits (or can't be counted: as before) */
        send_now();
        return;
    }
    FIT_USED = tokens, FIT_CTX = n_ctx;
    int from = newest_round();
    if (from > 0) {
        char *transcript = lc_tools_transcript(A.extra, 0, from);
        tell("%s", _("Summing up the tools so far …"));
        lc_sum_up(A.app, A.tool_sum ? A.tool_sum : "", transcript ? transcript : "", n_ctx, summed_up, NULL);
        free(transcript);
        return;
    }
    if (tokens > LC_LAST * n_ctx)
        too_full();
    else
        send_now();
}

/* the request as it would go now, counted against the context first */
static void fit_then_send(void)
{
    char *req = request_for(A.stream_of);
    if (!req) {
        end_answer(_("No model answers."));
        return;
    }
    lc_count(A.app, req, fitted, NULL);
    free(req);
}

static void tool_round(void)
{
    SxWidget *chat = A.chats[A.stream_of];
    A.think_gap = 1;
    SxJson *calls = sx_json_parse(A.calls, (size_t) -1, NULL);
    free(A.calls);
    A.calls = NULL;
    if (!calls || !sx_json_len(calls)) {
        sx_json_free(calls);
        end_answer(NULL);
        return;
    }
    if (!A.extra)
        A.extra = sx_json_new_array();
    SxJson *m = sx_json_new_object();       /* its turn: what it wrote so far, and what it asked for */
    sx_json_set(m, "role", sx_json_new_string("assistant"));
    sx_json_set(m, "content", sx_json_new_string(chat_text(chat, A.answer)));
    char *t = sx_json_write(calls, 0);
    sx_json_set(m, "tool_calls", t ? sx_json_parse(t, (size_t) -1, NULL) : sx_json_new_array());
    free(t);
    sx_json_push(A.extra, m);
    sx_json_free(A.queue);
    A.queue = calls;
    A.qi = 0;
    A.rounds++;
    A.tooling = 1;
    show_model();
    next_call();
}

/* The memories go into the prompt under a line that says what they are, each part under a title
 * as the model sees it ("About me" is about you, from your side). Those words are the user's to write, in
 * ~/AIcove/memory-words.txt:
 *     header: the line before them
 *     about-me: its title        (and story-so-far:, world:, style-and-rules:)
 * Until all five are there, the memories are kept in their files but not sent. Read for every
 * message, so a change counts at once. */
static char MEMORY_WORDS[N_MEMORY + 1][600];
static const char *MEMORY_HEADER;
static const char *MEMORY_TITLES[N_MEMORY];

static void memory_words(void)
{
    MEMORY_HEADER = NULL;
    for (int m = 0; m < N_MEMORY; m++)
        MEMORY_TITLES[m] = NULL;
    char dir[1024], path[1100];
    personas_dir(dir, sizeof dir);
    char *slash = strrchr(dir, '/');        /* ~/AIcove/personas → ~/AIcove */
    if (slash)
        *slash = 0;
    snprintf(path, sizeof path, "%s/memory-words.txt", dir);
    FILE *f = fopen(path, "re");
    if (!f)
        return;
    char line[700];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        char *colon = strchr(line, ':');
        if (!colon)
            continue;
        *colon = 0;
        char *v = colon + 1;
        while (*v == ' ')
            v++;
        sx_trim(line);
        if (!*v)
            continue;
        if (!strcmp(line, "header")) {
            snprintf(MEMORY_WORDS[N_MEMORY], sizeof MEMORY_WORDS[0], "%s", v);
            MEMORY_HEADER = MEMORY_WORDS[N_MEMORY];
        }
        for (int m = 0; m < N_MEMORY; m++)
            if (!strcmp(line, MEMORY_FILES[m])) {
                snprintf(MEMORY_WORDS[m], sizeof MEMORY_WORDS[0], "%s", v);
                MEMORY_TITLES[m] = MEMORY_WORDS[m];
            }
    }
    fclose(f);
}

/* a style's values over the persona's (as AIcove's chat: 1 Factual, 2 Creative, 3 Story) */
void app_style(SxJson *req, int style)
{
    switch (style) {
    case 1:
        sx_json_set(req, "temperature", sx_json_new_double(0.3));
        sx_json_set(req, "dry_multiplier", sx_json_new_double(0.0));
        sx_json_set(req, "xtc_probability", sx_json_new_double(0.0));
        break;
    case 2:
        sx_json_set(req, "temperature", sx_json_new_double(1.0));
        sx_json_set(req, "min_p", sx_json_new_double(0.05));
        sx_json_set(req, "dry_multiplier", sx_json_new_double(0.8));
        sx_json_set(req, "xtc_probability", sx_json_new_double(0.0));
        break;
    case 3:
        sx_json_set(req, "temperature", sx_json_new_double(1.1));
        sx_json_set(req, "min_p", sx_json_new_double(0.05));
        sx_json_set(req, "dry_multiplier", sx_json_new_double(0.8));
        sx_json_set(req, "xtc_probability", sx_json_new_double(0.5));
        sx_json_set(req, "xtc_threshold", sx_json_new_double(0.1));
        break;
    }
}

/* the prompt, then the memories (when their words are set); malloc'd */
static char *memories_for(const Persona *p);

/* the prompt, its memories, its knowledge (as AIcove: the parts with an empty line between) */
static char *prompt_for(const Persona *p)
{
    char *out = memories_for(p), *known = knowledge_for_prompt(p, A.n_ctx ? A.n_ctx : 8192, 1, &A.look_up);
    const char *more[] = { known, *p->files ? FILES_HINT : "" };     /* its knowledge; the file tools' hint */
    for (int k = 0; k < 2; k++)
        if (out && more[k] && *more[k]) {
            char *both = NULL;
            if (asprintf(&both, "%s%s%s", out, *out ? "\n\n" : "", more[k]) >= 0) {
                free(out);
                out = both;
            }
        }
    free(known);
    if (out)
        sx_trim(out);
    return out;
}

static char *memories_for(const Persona *p)
{
    size_t cap = strlen(p->prompt) + 1;
    char *out = malloc(cap);
    if (!out)
        return NULL;
    memcpy(out, p->prompt, cap);
    memory_words();
    int words = MEMORY_HEADER != NULL;
    for (int m = 0; m < N_MEMORY; m++)
        words = words && MEMORY_TITLES[m];
    if (!words)
        return out;
    int header = 0;
    for (int m = 0; m < N_MEMORY; m++) {
        char *t = persona_memory_read(p, m);
        if (t && *sx_trim(t)) {
            size_t need = strlen(out) + strlen(t) + strlen(MEMORY_HEADER) + strlen(MEMORY_TITLES[m]) + 8;
            char *more = realloc(out, need);
            if (more) {
                out = more;
                size_t l = strlen(out);
                if (!header)        /* the line saying what follows, once */
                    snprintf(out + l, need - l, "%s%s", l ? "\n\n" : "", MEMORY_HEADER);
                l = strlen(out);
                snprintf(out + l, need - l, "%s%s\n%s", l ? "\n\n" : "", MEMORY_TITLES[m], t);
                header = 1;
            }
        }
        free(t);
    }
    return out;
}




static void on_stats(int tokens, double per_second, int used, void *data)
{
    (void) data;
    (void) used;
    if (A.stream_of >= 0 && A.stream_of < A.np)
        tell(_("%s: %d tokens, %.1f a second"), A.p[A.stream_of].name, tokens, per_second);
}

/* ---- your pictures (as AIcove): with your message, whole, when the model has eyes ---- */
#define SEND_SIDE 1536              /* a picture you send is made at most this big (more costs the model time) */
/* A picture of yours goes along with your message if the model can see; else this note does. */
static const char NO_EYES[] = "[The user attached a picture here, but you can't see pictures.]";

static int model_sees(void)
{
    int r = running_index();
    if (r < 0)
        return 0;
    return r < A.nl ? *A.l[r].eyes != 0 : A.r[r - A.nl].eyes != 0;
}

static char *b64(const unsigned char *in, size_t n)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *out = malloc(4 * ((n + 2) / 3) + 1), *o = out;
    if (!out)
        return NULL;
    for (size_t i = 0; i < n; i += 3) {
        unsigned v = (unsigned) in[i] << 16 | (i + 1 < n ? (unsigned) in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        *o++ = T[v >> 18 & 63];
        *o++ = T[v >> 12 & 63];
        *o++ = i + 1 < n ? T[v >> 6 & 63] : '=';
        *o++ = i + 2 < n ? T[v & 63] : '=';
    }
    *o = 0;
    return out;
}

static const char *picture_type(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot)
        return NULL;
    if (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg"))
        return "image/jpeg";
    if (!strcasecmp(dot, ".png"))
        return "image/png";
    if (!strcasecmp(dot, ".webp"))
        return "image/webp";
    return NULL;
}

/* A message of yours as the model gets it: with its picture if the model has eyes. */
static SxJson *user_content(int who, SxWidget *chat, int i, int eyes)
{
    const char *text = chat_text(chat, i), *pic = chat_picture(chat, i);
    if (!pic)
        return sx_json_new_string(text);
    char path[1400];
    snprintf(path, sizeof path, "%s/%s", A.p[who].dir, pic);
    const char *kind = picture_type(path);
    FILE *f = eyes && kind ? fopen(path, "rbe") : NULL;
    char *bytes = NULL;
    size_t n = 0;
    if (f) {                        /* the whole file */
        long len = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
        if (len > 0 && fseek(f, 0, SEEK_SET) == 0 && (bytes = malloc((size_t) len)))
            n = fread(bytes, 1, (size_t) len, f) == (size_t) len ? (size_t) len : 0;
        fclose(f);
    }
    if (!n) {
        free(bytes);
        char *t = NULL;
        if (asprintf(&t, "%s\n\n%s", text, NO_EYES) < 0)
            return sx_json_new_string(NO_EYES);
        sx_trim(t);
        SxJson *s = sx_json_new_string(t);
        free(t);
        return s;
    }
    char *enc = b64((unsigned char *) bytes, n), *url = NULL;
    free(bytes);
    if (!enc || asprintf(&url, "data:%s;base64,%s", kind, enc) < 0)
        url = NULL;
    free(enc);
    SxJson *content = sx_json_new_array(), *part = sx_json_new_object(), *iu = sx_json_new_object();
    sx_json_set(iu, "url", sx_json_new_string(url ? url : ""));
    free(url);
    sx_json_set(part, "type", sx_json_new_string("image_url"));
    sx_json_set(part, "image_url", iu);
    sx_json_push(content, part);
    if (*text) {
        part = sx_json_new_object();
        sx_json_set(part, "type", sx_json_new_string("text"));
        sx_json_set(part, "text", sx_json_new_string(text));
        sx_json_push(content, part);
    }
    return content;
}

static SxJson *json_copy(SxJson *j)
{
    char *t = sx_json_write(j, 0);
    SxJson *c = t ? sx_json_parse(t, (size_t) -1, NULL) : NULL;
    free(t);
    return c ? c : sx_json_new_string("");
}

/* Two contents as one: plain text stays text; with pictures, a list of parts. */
static void join_content(SxJson *msg, SxJson *add)
{
    SxJson *was = sx_json_get(msg, "content");
    const char *a = sx_json_str(was), *b = sx_json_str(add);
    if (a && b) {
        char *both = NULL;
        if (*a && *b) {
            if (asprintf(&both, "%s\n\n%s", a, b) < 0)
                both = NULL;
        } else
            both = strdup(*a ? a : b);
        sx_json_set(msg, "content", sx_json_new_string(both ? both : ""));
        free(both);
        sx_json_free(add);
        return;
    }
    SxJson *parts = sx_json_new_array();
    SxJson *two[2] = { was, add };
    for (int k = 0; k < 2; k++) {
        const char *s = sx_json_str(two[k]);
        if (s) {
            SxJson *p = sx_json_new_object();
            sx_json_set(p, "type", sx_json_new_string("text"));
            sx_json_set(p, "text", sx_json_new_string(s));
            sx_json_push(parts, p);
        } else
            for (int i = 0; i < (int) sx_json_len(two[k]); i++)
                sx_json_push(parts, json_copy(sx_json_at(two[k], i)));
    }
    sx_json_free(add);
    sx_json_set(msg, "content", parts);
}

/* the tools that go along: knowledge (when it's looked up), web, pictures, voice (NULL none).
 * prompt_for first: it says whether knowledge is looked up */
static SxJson *tools_for(int who)
{
    /* as AIcove: the file tools (its "files:"), knowledge (when looked up), then web, pictures, voice */
    SxJson *defs = files_tools(A.p[who].files), *parts[3] = { machines_tools(A.p[who].machines, A.p[who].machine_commands),
                                                              A.look_up ? knowledge_tools() : NULL,
                                                              aitools_defs(A.tools[who] & 7) };
    for (int k = 0; k < 3; k++) {
        if (!parts[k])
            continue;
        if (!defs)
            defs = sx_json_new_array();
        for (int i = 0; i < (int) sx_json_len(parts[k]); i++)
            sx_json_push(defs, json_copy(sx_json_at(parts[k], i)));
        sx_json_free(parts[k]);
    }
    return defs;
}

static char *request_for(int who)
{
    const Persona *p = &A.p[who];
    SxWidget *chat = A.chats[who];
    SxJson *req = sx_json_new_object(), *msgs = sx_json_new_array();
    char *system = prompt_for(p);
    const char *sum;
    int covered = lc_current(chat, &sum);
    if (covered && system) {        /* the summary of the older messages, after the prompt */
        size_t need = strlen(system) + strlen(LC_HEADER) + strlen(sum) + 8;
        char *more = realloc(system, need);
        if (more) {
            system = more;
            size_t l = strlen(system);
            snprintf(system + l, need - l, "\n\n%s\n%s", LC_HEADER, sum);
            sx_trim(system);
        }
    }
    if (A.tool_sum && who == A.stream_of && system) {     /* this answer's older tools, summed up: after it */
        char *more = NULL;
        if (asprintf(&more, "%s\n\n%s%s%s", system, covered ? "" : LC_HEADER, covered ? "" : "\n", A.tool_sum) >= 0) {
            free(system);
            system = more;
        }
    }
    if (system && *system) {
        SxJson *m = sx_json_new_object();
        sx_json_set(m, "role", sx_json_new_string("system"));
        sx_json_set(m, "content", sx_json_new_string(system));
        sx_json_push(msgs, m);
    }
    free(system);
    int upto = A.extra && who == A.stream_of ? A.answer : chat_count(chat), last = -1, eyes = model_sees();
    for (int i = covered ? lc_index(chat, covered) : 0; i < upto; i++) {
        int w = chat_who(chat, i);
        if (w == CHAT_NOTE || w == CHAT_INFO || w == CHAT_PICTURE)
            continue;
        if (w == CHAT_MODEL && !*chat_text(chat, i))   /* an answer that only thought: nothing said */
            continue;
        SxJson *content = w == CHAT_YOU ? user_content(who, chat, i, eyes) : sx_json_new_string(chat_text(chat, i));
        if (w == last) {            /* two from the same side in a row (some models refuse that): one */
            join_content(sx_json_at(msgs, sx_json_len(msgs) - 1), content);
            continue;
        }
        last = w;
        SxJson *m = sx_json_new_object();
        sx_json_set(m, "role", sx_json_new_string(w == CHAT_YOU ? "user" : "assistant"));
        sx_json_set(m, "content", content);
        sx_json_push(msgs, m);
    }
    if (A.extra && who == A.stream_of)     /* what the tools gave this answer so far */
        for (int i = 0; i < (int) sx_json_len(A.extra); i++) {
            char *t = sx_json_write(sx_json_at(A.extra, i), 0);
            sx_json_push(msgs, t ? sx_json_parse(t, (size_t) -1, NULL) : sx_json_new_object());
            free(t);
        }
    sx_json_set(req, "messages", msgs);
    sx_json_set(req, "stream", sx_json_new_bool(1));
    SxJson *defs = A.no_tools && who == A.stream_of ? NULL : tools_for(who);
    if (defs)
        sx_json_set(req, "tools", defs);
    persona_settings_to(p, A.running, req);
    never_to(req, A.running);       /* the words no persona may use */
    /* the chat's own over the persona's (as AIcove: style, length, thinking) */
    int t = A.tools[who];
    app_style(req, CHAT_STYLE(t));
    static const int LENGTHS[] = { 0, 600, 2000, 6000 };
    if (CHAT_LENGTH(t))
        sx_json_set(req, "max_tokens", sx_json_new_int(LENGTHS[CHAT_LENGTH(t)]));
    if (t & CHAT_THINK_SET) {
        SxJson *kw = sx_json_new_object();
        sx_json_set(kw, "enable_thinking", sx_json_new_bool((t & CHAT_THINK_ON) != 0));
        sx_json_set(req, "chat_template_kwargs", kw);
    }
    char *text = sx_json_write(req, 0);
    sx_json_free(req);
    return text;
}

/* ---- a picture of yours to go with the next message: 📎, pasted or dropped (as AIcove) ---- */
static void attach_show(void)
{
    if (!*A.attach) {
        sx_widget_show(A.attach_lbl, 0);
        sx_window_relayout(A.win);
        return;
    }
    int w = 0, h = 0;
    uint32_t *px = sx_pic_pixels(A.attach, 0, &w, &h);
    free(px);
    const char *name = strrchr(A.attach, '/') ? strrchr(A.attach, '/') + 1 : A.attach;
    char t[600];
    /* TRANSLATORS: the picture's name, its width and height */
    snprintf(t, sizeof t, _("📎 %.200s (%d×%d) goes with your next message · remove"), A.attach_name[0] ? A.attach_name : name, w, h);
    sx_button_set_text(A.attach_lbl, t);
    sx_widget_show(A.attach_lbl, 1);
    sx_window_relayout(A.win);
}

/* path NULL: none; name: what it's called for you (a pasted one has none of its own) */
static void attach(const char *path, const char *name)
{
    if (path) {
        int w = 0, h = 0;
        uint32_t *px = sx_pic_pixels(path, 64, &w, &h);
        if (!px) {
            tell(_("Can't read %s as a picture."), path);
            return;
        }
        free(px);
    }
    if (strstr(A.attach, "/aicove-pasted-") && (!path || strcmp(path, A.attach)))
        unlink(A.attach);           /* a pasted one, kept until it went or another came */
    snprintf(A.attach, sizeof A.attach, "%s", path ? path : "");
    snprintf(A.attach_name, sizeof A.attach_name, "%s", name ? name : "");
    attach_show();
    sx_window_focus(A.win, A.input);
}

static void attach_removed(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    attach(NULL, NULL);
}

static void attach_chosen(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    (void) data;
    A.choosing = 0;
    if (code != 0 || !out)
        return;
    char path[1100];
    snprintf(path, sizeof path, "%s", out);
    sx_trim(path);
    if (*path)
        attach(path, NULL);
}

static void clip_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (A.choosing)
        return;
    const char *home = getenv("HOME");
    char start[1024];
    struct stat st;
    snprintf(start, sizeof start, "%s/Pictures", home ? home : "");
    if (stat(start, &st) != 0 || !S_ISDIR(st.st_mode))
        snprintf(start, sizeof start, "%s", home ? home : "/");
    char *argv[] = { (char *) chooser_self(), "--choose", "file", start, NULL };
    if (sx_run_async(A.app, argv, NULL, NULL, SX_RUN_QUIET, attach_chosen, NULL) >= 0)
        A.choosing = 1;
}

/* a file of these (or a file:// line) that is a picture */
static int picture_path_in(const char *text, char *out, size_t n)
{
    if (!text)
        return 0;
    char line[1100];
    snprintf(line, sizeof line, "%.*s", (int) strcspn(text, "\r\n"), text);
    sx_trim(line);
    const char *p = !strncmp(line, "file://", 7) ? line + 7 : line;
    struct stat st;
    if (*p != '/' || stat(p, &st) != 0 || !S_ISREG(st.st_mode) || !sx_pic_is_picture(p))
        return 0;
    snprintf(out, n, "%s", p);
    return 1;
}

/* Ctrl+V in the field: a picture first, then a picture file, else the text as always */
static void pasted_text(const char *text, void *data)
{
    (void) data;
    char path[1100];
    if (picture_path_in(text, path, sizeof path)) {
        attach(path, NULL);
        return;
    }
    if (A.input->cls->key)          /* the field pastes it itself */
        A.input->cls->key(A.input, XK_v, "", ControlMask);
}

static void pasted_files(const char *files, void *data)
{
    (void) data;
    char path[1100];
    for (const char *at = files; at && *at; at += strcspn(at, "\n"), at += *at == '\n')
        if (picture_path_in(at, path, sizeof path)) {
            attach(path, NULL);
            return;
        }
    sx_clip_get(A.app, pasted_text, NULL);
}

static void pasted_image(const unsigned char *bytes, size_t len, const char *ext, void *data)
{
    (void) data;
    if (!bytes || !len) {
        sx_clip_get_files(A.app, pasted_files, NULL);
        return;
    }
    char tmp[1100];                 /* one file of ours, the next paste takes its place */
    const char *run = getenv("XDG_RUNTIME_DIR"), *home = getenv("HOME");
    if (run && *run && access(run, W_OK) == 0)
        snprintf(tmp, sizeof tmp, "%s/aicove-pasted-%d%s", run, (int) getpid(), ext ? ext : ".png");
    else
        snprintf(tmp, sizeof tmp, "%s/.cache/aicove-pasted-%d%s", home ? home : "/tmp", (int) getpid(),
                 ext ? ext : ".png");
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    FILE *f = fd >= 0 ? fdopen(fd, "wb") : NULL;
    if (!f)
        return;
    int ok = fwrite(bytes, 1, len, f) == len;
    ok = fclose(f) == 0 && ok;
    if (ok)
        attach(tmp, _("pasted picture"));
}

static void dropped(SxWindow *w, char **paths, int n, void *data)
{
    (void) w;
    (void) data;
    char path[1100];
    for (int i = 0; i < n; i++)
        if (picture_path_in(paths[i], path, sizeof path)) {
            attach(path, NULL);
            return;
        }
}

/* the picture into the persona's pictures/, at most SEND_SIDE: its name there ("" failed) */
static void save_attachment(int who, char *out, size_t n)
{
    *out = 0;
    char dir[1300], base[64], name[96], path[1400];
    snprintf(dir, sizeof dir, "%s/pictures", A.p[who].dir);
    sx_mkdirs(dir, 0755);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(base, sizeof base, "you-%Y%m%d-%H%M%S", &tm);
    int w = 0, h = 0;
    uint32_t *px = sx_pic_pixels(A.attach, 0, &w, &h);
    if (!px)
        return;
    const char *kind = picture_type(A.attach);
    int keep = kind && w <= SEND_SIDE && h <= SEND_SIDE;     /* small enough: the file as it is */
    const char *ext = keep ? strrchr(A.attach, '.') : ".png";
    for (int k = 1; k < 100; k++) {
        if (k == 1)
            snprintf(name, sizeof name, "%s%s", base, ext);
        else
            snprintf(name, sizeof name, "%s-%d%s", base, k, ext);
        snprintf(path, sizeof path, "%s/%s", dir, name);
        struct stat st;
        if (stat(path, &st) != 0)
            break;
    }
    int ok = 0;
    if (keep) {
        free(px);
        FILE *in = fopen(A.attach, "rbe"), *o = in ? fopen(path, "wbe") : NULL;
        if (in && o) {
            char buf[65536];
            size_t got;
            ok = 1;
            while ((got = fread(buf, 1, sizeof buf, in)) > 0)
                ok = ok && fwrite(buf, 1, got, o) == got;
        }
        if (in)
            fclose(in);
        if (o && fclose(o) != 0)
            ok = 0;
    } else {
        free(px);
        px = sx_pic_pixels(A.attach, SEND_SIDE, &w, &h);
        ok = px && sx_pic_save_png(path, px, w, h, NULL, NULL, 0);     /* 1: written */
        free(px);
    }
    if (ok)
        snprintf(out, n, "pictures/%s", name);
    else
        unlink(path);               /* nothing half written left behind */
}

static void send_message(void)
{
    if (A.keeping) {                /* the older messages being summarised: Stop ends it, no answer */
        lc_cancel();
        return;
    }
    if (A.stream) {                 /* the button says Stop */
        stream_stop(A.stream);
        return;
    }
    if (A.resume) {                 /* the model comes back for the answer: it ends now */
        A.resume = 0;
        A.tooling = 0;
        end_answer(NULL);
        return;
    }
    if (A.tooling) {                /* a tool runs: the answer ends when it's back */
        A.cancel = 1;
        machines_stop();            /* a command on a machine: ended now */
        lc_cancel();                /* and the tools being summed up */
        tell("%s", _("Stopping …"));
        return;
    }
    if (!A.np || !A.chosen)
        return;
    if (!*sx_textbox_get(A.input) && !*A.attach)
        return;
    int sel = n_entries() ? sx_dropdown_get(A.mdrop) : -1;
    if (sel >= 0 && !(*A.running && running_index() == sel)) {     /* its model isn't answering yet */
        if (model_wanted()) {
            if (!A.pending)
                tell(_("Waiting for %s"), ename(sel));
            A.pending = 1;          /* it goes as soon as the model answers */
            if (!A.timer) {
                A.ticks = 0;
                wait_again(1000);
            }
            return;
        }
    }
    char *text = strdup(sx_textbox_get(A.input));
    if (!text)
        return;
    sx_trim(text);
    if (!*text && !*A.attach) {
        free(text);
        return;
    }
    char pic[200] = "";
    if (*A.attach) {
        save_attachment(A.cur, pic, sizeof pic);
        if (!*pic) {
            tell("%s", _("Couldn't keep the picture."));
            free(text);
            return;
        }
    }
    SxWidget *chat = A.chats[A.cur];
    int mine = chat_add(chat, CHAT_YOU, text);
    if (*pic)
        chat_set_picture(chat, mine, pic);
    attach(NULL, NULL);
    free(text);
    sx_textbox_set(A.input, "");
    history_save(&A.p[A.cur], A.files[A.cur], chat, A.tools[A.cur]);
    show_chosen();
    sx_window_relayout(A.win);
    start_answer();
}

/* the model answers the chat shown as it is now (after your message, or again) */
static void answer_now(int who);
/* ---- a long chat (longchat.c, as AIcove's summary.py): kept up before each answer ---- */
/* what goes with every request besides the messages: the prompt and memories, the tools */
static char *fixed_for(int who)
{
    char *system = prompt_for(&A.p[who]), *tools = NULL, *out = NULL;
    SxJson *defs = tools_for(who);
    tools = defs ? sx_json_write(defs, 0) : NULL;
    sx_json_free(defs);
    if (asprintf(&out, "%s%s", system ? system : "", tools ? tools : "[]") < 0)
        out = NULL;
    free(system);
    free(tools);
    return out;
}

/* the "So far" box shows while the summary is valid */
static void sofar_update(int who)
{
    if (who < 0 || who >= A.np)
        return;
    const char *text;
    chat_sofar(A.chats[who], lc_current(A.chats[who], &text) > 0, A.p[who].name);
}

static void keep_say(const char *text, void *data)
{
    (void) data;
    snprintf(A.saying, sizeof A.saying, "%s", text);
    if (*text)
        tell("%s", text);
    show_model();
}

static void keep_done(int changed, const char *error, void *data)
{
    int now = data != NULL;         /* Summarise pressed: no answer after it */
    A.keeping = 0;
    A.tooling = 0;
    int who = A.stream_of;
    if (who < 0 || who >= A.np) {
        set_busy(0);
        return;
    }
    SxWidget *chat = A.chats[who];
    if (changed) {
        history_save(&A.p[who], A.files[who], chat, A.tools[who]);
        sofar_update(who);
    }
    int stopped = error && !strcmp(error, "stopped");
    if (error && !stopped) {
        /* Never block a chat because summarising failed: it goes on as it is. */
        char note[600];
        snprintf(note, sizeof note, _("Couldn't summarise the older messages (%s)."), error);
        chat_add(chat, CHAT_NOTE, note);
    }
    if (now || stopped) {
        if (stopped)
            tell("%s", _("Stopped"));
        set_busy(0);
        measure(1);
        return;
    }
    answer_now(who);
}

/* the older messages summarised first when the chat has grown past LC_TRIGGER (now: by hand) */
static void keep_up(int who, int now)
{
    char *fixed = fixed_for(who);
    A.stream_of = who;
    snprintf(A.stream_id, sizeof A.stream_id, "%s", A.p[who].id);
    A.keeping = 1;
    A.tooling = 1;                  /* busy: Send says Stop, nothing else starts */
    set_busy(1);
    lc_keep_up(A.app, A.chats[who], fixed ? fixed : "", now, keep_say, keep_done, now ? (void *) 1 : NULL);
    free(fixed);
}

static void start_answer(void)
{
    keep_up(A.cur, 0);
}

/* ---- the meter: how full the context is with the chat shown (measured as keep_up does) ---- */
static void meter_hide(void)
{
    if (A.meter->visible || A.summarise->visible) {
        sx_widget_show(A.meter, 0);
        sx_widget_show(A.summarise, 0);
        sx_window_relayout(A.win);
    }
}

static void measured(int used, int n_ctx, void *data)
{
    char *key = data;
    A.measuring = 0;
    int same = !strcmp(key, A.measured_for);
    free(key);
    if (used < 0) {
        *A.measured_for = 0;
        meter_hide();
        return;
    }
    if (!same) {                    /* the chat changed meanwhile: again */
        measure(0);
        return;
    }
    meter_set(A.meter, used, n_ctx);
    const char *text;
    int covered = lc_current(A.chats[A.cur], &text);
    sx_widget_show(A.meter, 1);
    sx_widget_show(A.summarise, lc_saved(A.chats[A.cur]) - covered >= 4);
    sx_window_relayout(A.win);
}

/* Measured again when the chat, its length or the model changed, or when asked (again) */
static void measure(int again)
{
    if (!A.meter)
        return;
    int sel = n_entries() ? sx_dropdown_get(A.mdrop) : -1;
    if (!A.np || !A.chosen || !*A.running || sel < 0 || running_index() != sel || A.stream || A.tooling ||
        A.keeping || lc_busy()) {
        *A.measured_for = 0;
        meter_hide();
        return;
    }
    const char *text;
    SxWidget *chat = A.chats[A.cur];
    int covered = lc_current(chat, &text);
    char key[400];
    snprintf(key, sizeof key, "%.120s|%d|%d|%d|%zu|%.200s|%d", A.p[A.cur].id, chat_count(chat), lc_saved(chat), covered,
             strlen(text), A.running, A.tools[A.cur]);
    if (A.measuring) {
        if (again)
            *A.measured_for = 0;    /* the answer that comes measures again */
        return;
    }
    if (!strcmp(key, A.measured_for) && !again)
        return;
    snprintf(A.measured_for, sizeof A.measured_for, "%s", key);
    char *fixed = fixed_for(A.cur), *k = strdup(key);
    if (!k) {
        free(fixed);
        return;
    }
    A.measuring = 1;
    lc_usage(A.app, chat, fixed ? fixed : "", measured, k);
    free(fixed);
}

static void summarise_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (!A.np || !A.chosen || A.stream || A.tooling || A.keeping || lc_busy())
        return;
    snprintf(A.saying, sizeof A.saying, "%s", _("Summarising the older messages…"));
    keep_up(A.cur, 1);
}

/* the "So far" box: edit it, or drop it (the next message makes a new one if needed) */
static void drop_answer(int button, const char *text, int ticked, void *d)
{
    (void) text;
    (void) ticked;
    char *id = d;
    int who = index_of(id);
    free(id);
    if (button != 1 || who < 0)
        return;
    chat_summary_set(A.chats[who], NULL, 0, NULL, 0);
    history_save(&A.p[who], A.files[who], A.chats[who], A.tools[who]);
    sofar_update(who);
    measure(1);
}

static void answer_now(int who)
{
    SxWidget *chat = A.chats[who];
    char *req = request_for(who);
    A.stream_of = who;
    snprintf(A.stream_id, sizeof A.stream_id, "%s", A.p[who].id);
    A.answer = chat_add(chat, CHAT_MODEL, "");
    static const StreamCalls calls = { on_piece, on_thinking, on_done, on_stats, on_tool_calls, NULL };
    A.rounds = A.tooling = A.cancel = A.resume = 0;
    A.answer_model = running_index();
    A.stream = req ? stream_start(A.app, req, &calls) : NULL;
    free(req);
    if (!A.stream) {
        chat_remove(chat, A.answer);
        chat_add(chat, CHAT_NOTE, _("No model answers."));
        set_busy(0);
        measure(1);
        return;
    }
    tell(_("%s is answering"), A.p[who].name);
    llama_used();                   /* the idle stop counts from here */
    set_busy(1);
    check_model();
}

static void send_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    send_message();
}

static void empty_chat(int i);
static int index_of(const char *id);
static void show_chosen(void);

static void fresh_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (!A.np || !A.chosen)
        return;
    if (A.stream && A.stream_of == A.cur) {
        chat_add(A.chats[A.cur], CHAT_NOTE, _("Stop the answer first."));
        return;
    }
    tell(_("New chat with %s"), A.p[A.cur].name);
    empty_chat(A.cur);
}

/* persona i's chat empty, no file: a new one (the one before stays in its file, unless deleted) */
static void empty_chat(int i)
{
    chat_clear(A.chats[i]);
    A.tools[i] = 0;                 /* a new chat: no tools until you switch them on */
    A.files[i][0] = 0;
    history_pending_title(A.p[i].id, "");     /* a new one: no title yet */
    if (i != A.cur)
        return;
    if (A.chat_title)
        sx_entry_set(A.chat_title, "");
    badge_off();
    show_chosen();
    sx_window_relayout(A.win);
    sx_window_focus(A.win, A.input);
}

/* 🗑: the open chat into the trash, after a question (a stray click here is easy) */
static void del_answer(int button, const char *text, int ticked, void *d)
{
    (void) text;
    (void) ticked;
    char *id = d;
    int i = index_of(id);
    if (button == 1 && i >= 0 && *A.files[i]) {
        if (A.stream && A.stream_of == i)
            chat_add(A.chats[i], CHAT_NOTE, _("Stop the answer first."));
        else if (history_trash(&A.p[i], A.files[i]))
            tell("%s", _("Couldn't move the chat to the trash"));
        else {
            tell("%s", _("Chat moved to the trash"));
            empty_chat(i);
        }
    }
    free(id);
}

static void del_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (!A.np || !A.chosen || !*A.files[A.cur])
        return;
    if (A.stream && A.stream_of == A.cur) {
        chat_add(A.chats[A.cur], CHAT_NOTE, _("Stop the answer first."));
        return;
    }
    char t[400] = "", text[600];
    history_title(&A.p[A.cur], A.files[A.cur], t, sizeof t);
    if (*t)
        snprintf(text, sizeof text, _("Delete the chat \"%s\"? It goes into the trash."), t);
    else
        snprintf(text, sizeof text, "%s", _("Delete this chat? It goes into the trash."));
    static const char *const B[] = { N_("Cancel"), N_("Delete") };
    const char *b[2] = { _(B[0]), _(B[1]) };
    SxAskOpts o = { .danger = 1 };
    char *id = strdup(A.p[A.cur].id);
    if (id)
        sx_ask_full(A.app, A.win, _("Delete"), text, b, 2, &o, del_answer, id);
}

/* the history window deleted one: if it's open here, this persona starts a new one */
static void history_deleted(const char *id, const char *file)
{
    int i = index_of(id);
    if (i >= 0 && !strcmp(A.files[i], file) && !(A.stream && A.stream_of == i))
        empty_chat(i);
}

/* ---- choosing a persona ---- */
static void load_face(void)
{
    if (A.np && A.chosen)
        face_set(A.portrait, A.p[A.cur].picture, A.p[A.cur].name);
    else
        face_set(A.portrait, NULL, "");
}

/* the persona bar: open to choose, closed for the chat */
static void show_bar(int open)
{
    A.bar = open;
    sx_widget_show(A.list, open);
    sx_widget_show(A.add, open);
    sx_window_relayout(A.win);
    sx_window_redraw(A.win);
}

static void menu_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    show_bar(!A.bar);
}

/* a saved chat chosen in the history window: into the main window */
static int index_of(const char *id);
static void pick(int i);

static void chat_chosen(const char *id, const char *file)
{
    int i = index_of(id);
    if (i < 0)
        return;
    if (A.stream && A.stream_of == i) {
        chat_add(A.chats[i], CHAT_NOTE, _("Stop the answer first."));
        return;
    }
    int err = history_load(&A.p[i], file, A.chats[i], &A.tools[i]);
    if (err) {
        char t[400];
        snprintf(t, sizeof t, _("Couldn't open that chat: %s"), strerror(err));
        chat_add(A.chats[i], CHAT_NOTE, t);
        return;
    }
    snprintf(A.files[i], CHAT_FILE, "%s", file);
    show_chosen();
    sx_window_relayout(A.win);
    tell(_("Chat opened: %s"), file);
    if (i != A.cur || !A.chosen) {
        pick(i);
        plist_set(A.list, i);
    }
}

static void edit(int i);

static void edit_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (A.np && A.chosen)
        edit(A.cur);
}

/* Settings, at Models: the models, llama-server, where they are */
static void settings_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    never_model(A.running);         /* Never write's tab says what this model can't block */
    settings_open("models");
}

/* Stop all: an answer on its way ends first, then the model and the helpers go */
static void stopped_all(SxApp *app, void *data)
{
    (void) app;
    (void) data;
    check_model();
}

static void stopall_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (A.stream)
        stream_stop(A.stream);
    if (A.tooling) {
        A.cancel = 1;
        machines_stop();
        lc_cancel();
    }
    A.start_next = -1;
    A.starting = -1;
    A.pending = 0;
    A.resume = 0;
    char msg[700];
    tools_stop_all(msg, sizeof msg);
    *A.running = 0;
    tell("%s", msg);
    show_model();
    update_button();
    sx_after(A.app, 1500, stopped_all, NULL);
}

static void save_settings(void)
{
    if (*A.files[A.cur])            /* a chat with a file: its settings saved with it at once */
        history_save(&A.p[A.cur], A.files[A.cur], A.chats[A.cur], A.tools[A.cur]);
}

static void tool_clicked(SxWidget *w, void *d)
{
    int k = (int) (intptr_t) d;
    if (!A.np || !A.chosen)
        return;
    if (k == 3)                     /* thinking: the chat's own from now on */
        A.tools[A.cur] = (A.tools[A.cur] & ~CHAT_THINK_ON) | CHAT_THINK_SET | (((Pill *) w)->on ? CHAT_THINK_ON : 0);
    else if (((Pill *) w)->on)
        A.tools[A.cur] |= 1 << k;
    else
        A.tools[A.cur] &= ~(1 << k);
    save_settings();
    static const char *const NAMES[] = { N_("Web"), N_("Pictures"), N_("Voice"), N_("Thinking") };
    tell(((Pill *) w)->on ? _("%s on for this chat") : _("%s off for this chat"), _(NAMES[(int) (intptr_t) d]));
}

static void length_changed(SxWidget *w, void *d)
{
    (void) d;
    if (!A.np || !A.chosen)
        return;
    A.tools[A.cur] = CHAT_WITH_LENGTH(A.tools[A.cur], sx_dropdown_get(w));
    save_settings();
}

static void style_changed(SxWidget *w, void *d)
{
    (void) d;
    if (!A.np || !A.chosen)
        return;
    A.tools[A.cur] = CHAT_WITH_STYLE(A.tools[A.cur], sx_dropdown_get(w));
    save_settings();
}

static void agent_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    jobs_all_window(A.app, chat_chosen);
}

static void clock_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (A.np && A.chosen)
        jobs_persona_window(A.app, &A.p[A.cur], chat_chosen);
}

static void hist_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (A.np && A.chosen)
        history_window(A.app, &A.p[A.cur], chat_chosen);
}

/* thinking for the chat shown: its own, else the persona's */
static int thinks(int who)
{
    int t = A.tools[who];
    if (t & CHAT_THINK_SET)
        return (t & CHAT_THINK_ON) != 0;
    const char *v = settings_get(&A.p[who].set, "thinking");
    return v && !strcasecmp(v, "on");
}

/* chosen or not: what only makes sense with a persona */
static void show_tools(void)
{
    int on = A.np && A.chosen;
    for (int k = 0; k < 4; k++) {
        sx_widget_show(A.tool_btn[k], on);
        pill_set(A.tool_btn[k], on && (k < 3 ? (A.tools[A.cur] & (1 << k)) != 0 : thinks(A.cur)));
    }
    sx_widget_show(A.len_drop, on);
    sx_widget_show(A.style_drop, on);
    for (int k = 0; k < 2; k++)       /* only when there's a choice */
        if (A.from_drop[k])
            sx_widget_show(A.from_drop[k], on && A.from_n[k] > 1);
    if (on) {
        sx_dropdown_set(A.len_drop, CHAT_LENGTH(A.tools[A.cur]));
        sx_dropdown_set(A.style_drop, CHAT_STYLE(A.tools[A.cur]));
    }
}

/* the knowledge button: its tip says how much there is and how it's used (as AIcove's) */
static void know_tip(int who)
{
    long tokens = 0;
    int n = knowledge_count(&A.p[who], &tokens);
    char how[300], num[32];
    if (!n)
        snprintf(how, sizeof how, "%s", _("None yet: Add… text, Markdown, PDF, EPUB or Word files in the window this opens."));
    else {
        commas((int) tokens, num, sizeof num);
        snprintf(how, sizeof how, _("%d file(s), about %s tokens. Up to a quarter of the model's context goes into every "
                                    "chat as it is; more than that, and the persona looks things up in it."), n, num);
    }
    Icon *i = (Icon *) A.know;
    if (n)
        snprintf(i->tip, sizeof i->tip, _("Knowledge (%d): material this persona works from. %s"), n, how);
    else
        snprintf(i->tip, sizeof i->tip, _("Knowledge: material this persona works from. %s"), how);
}

static void know_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    if (!A.np || !A.chosen)
        return;
    knowledge_window(A.app, &A.p[A.cur], chooser_self());   /* its files, Add…, into the trash */
}

static void writing_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    writing_window(A.app);
}

/* the chat's title into its field (not while you type in it) */
static void title_show(void)
{
    if (!A.chat_title)
        return;
    sx_widget_show(A.chat_title, A.np && A.chosen);
    if (!A.np || !A.chosen || A.win->focus == A.chat_title)
        return;
    char t[400] = "";
    if (*A.files[A.cur])
        history_title(&A.p[A.cur], A.files[A.cur], t, sizeof t);
    else
        snprintf(t, sizeof t, "%s", history_pending(A.p[A.cur].id));
    if (strcmp(t, sx_entry_get(A.chat_title)))
        sx_entry_set(A.chat_title, t);
}

static void title_entered(SxWidget *w, void *d)
{
    (void) d;
    if (!A.np || !A.chosen)
        return;
    char t[400];
    snprintf(t, sizeof t, "%s", sx_entry_get(w));
    for (char *c = t; *c; c++)
        if (*c == '\n' || *c == '\t')
            *c = ' ';
    sx_trim(t);
    if (*A.files[A.cur]) {
        if (history_set_title(&A.p[A.cur], A.files[A.cur], t)) {
            tell("%s", _("The title couldn't be saved"));
            return;
        }
    } else {
        history_pending_title(A.p[A.cur].id, t);    /* with its first message */
    }
    tell(*t ? _("Title: %s") : "%s", *t ? t : _("Title removed"));
    sx_window_focus(A.win, A.input);
}

static void show_chosen(void)
{
    show_tools();
    title_show();
    if (A.del)
        sx_widget_show(A.del, A.np && A.chosen && *A.files[A.cur]);
    if (A.np && A.chosen)
        sofar_update(A.cur);
    sx_widget_show(A.hist, A.chosen);
    /* + new chat: only when there's something in this one (a fresh chat needs no new one) */
    int said = 0;
    for (int i = 0; A.np && A.chosen && i < chat_count(A.chats[A.cur]) && !said; i++)
        said = chat_who(A.chats[A.cur], i) != CHAT_NOTE && chat_who(A.chats[A.cur], i) != CHAT_INFO;
    sx_widget_show(A.fresh, said);
    sx_widget_show(A.edit, A.chosen);
    sx_widget_show(A.clock, A.chosen);
    sx_widget_show(A.know, A.chosen);
    if (A.chosen && A.np)
        know_tip(A.cur);
    sx_widget_show(A.mdrop, A.chosen);     /* the model is the persona's: shown with it */
    sx_widget_show(A.mbutton, A.chosen);
    sx_widget_show(A.model, A.chosen);
    sx_widget_disable(A.input, !A.chosen);
    sx_widget_disable(A.send, !A.chosen);
    if (A.clip)                     /* a picture goes to someone */
        sx_widget_show(A.clip, A.chosen);
    if (A.mic)                      /* and so do your words */
        sx_widget_show(A.mic, A.chosen);
    measure(0);
}

static void pick(int i)
{
    if (i < 0 || i >= A.np)
        return;
    sx_widget_show(A.chats[A.cur], 0);
    A.cur = i;
    A.chosen = 1;
    show_chosen();
    sx_widget_show(A.chats[A.cur], 1);
    sx_label_set(A.title, A.p[i].name);
    badge_off();
    load_face();
    load_models();
    ask_machines();
    choose_for_persona();
    show_model();
    update_button();
    sx_window_relayout(A.win);
    sx_window_redraw(A.win);
    sx_window_focus(A.win, A.input);
}

static void list_changed(SxWidget *w, void *d)
{
    (void) d;
    pick(plist_get(w));            /* the bar stays open until a model starts */
    check_model();
}

/* ---- the list read anew (a persona saved, made, copied, deleted): each keeps its chat ---- */
/* the list's rows: names and portraits */
static void list_fill(int selected)
{
    const char **pics = calloc((size_t) (A.np ? A.np : 1), sizeof *pics);
    for (int i = 0; i < A.np && pics; i++)
        pics[i] = A.p[i].picture;
    plist_set_items(A.list, A.names, pics, A.np, selected);
    free(pics);
}

static int index_of(const char *id)
{
    for (int i = 0; i < A.np; i++)
        if (!strcmp(A.p[i].id, id))
            return i;
    return -1;
}

static void reload(const char *select)
{
    char want[128];
    snprintf(want, sizeof want, "%s", select ? select : A.np ? A.p[A.cur].id : "");
    Persona *np;
    int n = personas_load(&np);
    SxWidget **chats = calloc((size_t) (n ? n : 1), sizeof *chats);
    const char **names = calloc((size_t) (n ? n : 1), sizeof *names);
    char (*files)[CHAT_FILE] = calloc((size_t) (n ? n : 1), sizeof *files);
    int *tools = calloc((size_t) (n ? n : 1), sizeof *tools);
    if (!chats || !names || !files || !tools) {
        free(chats);
        free(names);
        free(files);
        free(tools);
        personas_free(np, n);
        return;
    }
    for (int i = 0; i < n; i++) {
        names[i] = np[i].name;
        int was = index_of(np[i].id);
        if (was >= 0) {
            chats[i] = A.chats[was];
            A.chats[was] = NULL;
            memcpy(files[i], A.files[was], sizeof files[i]);
            tools[i] = A.tools[was];
        } else {
            char empty[300];
            snprintf(empty, sizeof empty, _("Say hello to %s."), np[i].name);
            chats[i] = chat_new(A.win, empty);
        }
        chat_set_dir(chats[i], np[i].dir);
        chat_listen(chats[i], *np[i].voice != 0);
        chat_on_picture(chats[i], picture_icon, NULL);
        chat_on_action(chats[i], msg_action, NULL);
        chat_on_remember(chats[i], remember, NULL);
        sx_widget_show(chats[i], 0);
    }
    for (int i = 0; i < A.np; i++)  /* the chats of personas that went */
        if (A.chats[i])
            sx_widget_destroy(A.chats[i]);
    personas_free(A.p, A.np);
    free(A.chats);
    free(A.names);
    free(A.files);
    free(A.tools);
    A.tools = tools;
    A.p = np;
    A.np = n;
    A.chats = chats;
    A.names = names;
    A.files = files;
    if (A.stream)
        A.stream_of = index_of(A.stream_id);
    int cur = index_of(want);
    if (cur < 0)                    /* the chosen one went (deleted): nobody chosen */
        A.chosen = 0;
    A.cur = cur >= 0 ? cur : 0;
    list_fill(A.np && A.chosen ? A.cur : -1);
    if (A.np && A.chosen) {
        sx_widget_show(A.chats[A.cur], 1);
        pick(A.cur);
    } else {
        sx_label_set(A.title, A.np ? _("Choose a persona") : _("No personas"));
        load_face();
        show_chosen();
        show_model();
        sx_window_relayout(A.win);
    }
}

/* a persona dragged to another place in the bar: the order kept (order.txt), the list read anew */
static void list_moved(SxWidget *w, int from, int to, void *d)
{
    (void) w; (void) d;
    if (from < 0 || from >= A.np || to < 0 || to >= A.np)
        return;
    const char **ids = calloc((size_t) A.np, sizeof *ids);
    if (!ids)
        return;
    for (int i = 0, k = 0; i < A.np; i++) {
        if (i == from)
            continue;
        if (k == to)
            ids[k++] = A.p[from].id;
        ids[k++] = A.p[i].id;
    }
    if (to == A.np - 1)
        ids[to] = A.p[from].id;
    if (personas_save_order(ids, A.np))
        tell(_("The order couldn't be saved"));
    free(ids);
    reload(NULL);
}

static void saved(const char *old_id, const char *id)
{
    tell(_("Saved %s"), id);
    /* renamed: its folder too; the chat (and an answer coming) go with it */
    if (strcmp(old_id, id)) {
        int i = index_of(old_id);
        if (i >= 0)
            snprintf(A.p[i].id, sizeof A.p[i].id, "%s", id);
        if (A.stream && !strcmp(A.stream_id, old_id))
            snprintf(A.stream_id, sizeof A.stream_id, "%s", id);
    }
    reload(NULL);
}

/* ---- new, edit, duplicate, delete ---- */
static void edit(int i)
{
    if (i >= 0 && i < A.np)
        editor_open(A.p[i].id, saved);
}

static void row_action(SxWidget *w, int row, int action, void *d)
{
    (void) w;
    (void) action;
    (void) d;
    edit(row);
}

static void say(const char *what, int err)
{
    char t[600];
    snprintf(t, sizeof t, "%s: %s", what, strerror(err));
    if (A.np && A.chosen)
        chat_add(A.chats[A.cur], CHAT_NOTE, t);
    tell("%s", t);
}

static void new_answer(int button, const char *text, void *d)
{
    (void) d;
    char name[128];
    snprintf(name, sizeof name, "%s", text ? text : "");
    sx_trim(name);
    if (button != 1 || !*name)
        return;
    char id[128];
    int err = persona_create(name, id, sizeof id);
    if (err) {
        say(_("Couldn't make the persona"), err);
        return;
    }
    reload(id);
    tell(_("Made %s"), name);
    editor_open(id, saved);
}

static void new_persona(void)
{
    static const char *const B[] = { N_("Cancel"), N_("Make") };
    const char *b[2] = { _(B[0]), _(B[1]) };
    sx_ask_text(A.app, A.win, _("New persona"), _("Its name:"), "", -1, b, 2, new_answer, NULL);
}

static void add_clicked(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    new_persona();
}

static void copy_answer(int button, const char *text, void *d)
{
    char *id = d;
    int i = index_of(id);
    free(id);
    char name[128];
    snprintf(name, sizeof name, "%s", text ? text : "");
    sx_trim(name);
    if (button != 1 || !*name || i < 0)
        return;
    char nid[128];
    int err = persona_duplicate(&A.p[i], name, nid, sizeof nid);
    if (err) {
        say(_("Couldn't copy the persona"), err);
        return;
    }
    reload(nid);
}

static void duplicate(int i)
{
    if (i < 0 || i >= A.np)
        return;
    char value[200];
    /* TRANSLATORS: the name a copy of a persona gets first */
    snprintf(value, sizeof value, _("%s (copy)"), A.p[i].name);
    static const char *const B[] = { N_("Cancel"), N_("Copy") };
    const char *b[2] = { _(B[0]), _(B[1]) };
    char *id = strdup(A.p[i].id);
    if (id)
        sx_ask_text(A.app, A.win, _("Duplicate"), _("The copy's name:"), value, -1, b, 2, copy_answer, id);
}

static void delete_answer(int button, const char *text, int ticked, void *d)
{
    (void) text;
    (void) ticked;
    char *id = d;
    int i = index_of(id);
    if (button == 1 && i >= 0) {
        editor_close(id);
        int err = persona_trash(&A.p[i]);
        if (err)
            say(_("Couldn't move it to the trash"), err);
        else {
            tell(_("Deleted %s (in the trash)"), id);
            reload(i == A.cur ? NULL : A.p[A.cur].id);
        }
    }
    free(id);
}

static void delete(int i)
{
    if (i < 0 || i >= A.np)
        return;
    if (A.stream && !strcmp(A.stream_id, A.p[i].id)) {
        chat_add(A.chats[A.cur], CHAT_NOTE, _("Stop the answer first."));
        return;
    }
    char text[500];
    snprintf(text, sizeof text, _("Delete %s? It goes into the trash."),
             A.p[i].name);
    static const char *const B[] = { N_("Cancel"), N_("Delete") };
    const char *b[2] = { _(B[0]), _(B[1]) };
    SxAskOpts o = { .danger = 1 };
    char *id = strdup(A.p[i].id);
    if (id)
        sx_ask_full(A.app, A.win, _("Delete"), text, b, 2, &o, delete_answer, id);
}

static int MENU_ROW;

static void menu_edit(SxMenu *m, int item, void *d) { (void) m; (void) item; (void) d; edit(MENU_ROW); }
static void menu_copy(SxMenu *m, int item, void *d) { (void) m; (void) item; (void) d; duplicate(MENU_ROW); }
static void menu_delete(SxMenu *m, int item, void *d) { (void) m; (void) item; (void) d; delete(MENU_ROW); }
static void menu_new(SxMenu *m, int item, void *d) { (void) m; (void) item; (void) d; new_persona(); }

static void menu_done(SxMenu *m, void *d)
{
    (void) d;
    sx_menu_free(m);
}

static void list_menu(SxWidget *w, int row, void *d)
{
    (void) w;
    (void) d;
    MENU_ROW = row;
    SxMenu *m = sx_menu_new(A.app);
    if (row >= 0 && row < A.np) {
        sx_menu_add(m, _("Edit…"), menu_edit, NULL);
        sx_menu_add(m, _("Duplicate…"), menu_copy, NULL);
        sx_menu_add_separator(m);
        sx_menu_add(m, _("Delete…"), menu_delete, NULL);
    } else {
        sx_menu_add(m, _("New persona…"), menu_new, NULL);
    }
    sx_menu_on_done(m, menu_done, NULL);
    sx_menu_popup_at_pointer(m, 1);
}

/* ---- the window ---- */
static int on_key(SxWindow *w, KeySym ks, unsigned state, void *d)
{
    (void) d;
    if ((state & ControlMask) && (ks == XK_v || ks == XK_V) && w->focus == A.input && A.np && A.chosen) {
        sx_clip_get_image(A.app, pasted_image, NULL);   /* a picture pasted goes with the message */
        return 1;
    }
    if ((ks == XK_Return || ks == XK_KP_Enter) && w->focus == A.input && !(state & (ShiftMask | ControlMask))) {
        if (!A.stream)              /* while an answer comes Enter waits: only Stop or Escape end it */
            send_message();
        return 1;
    }
    if (ks == XK_Escape && A.stream) {
        stream_stop(A.stream);
        return 1;
    }
    if (ks == XK_Escape && A.tooling) {
        A.cancel = 1;
        machines_stop();
        lc_cancel();
        return 1;
    }
    if (ks == XK_Escape && A.bar && A.np && A.chosen) {
        show_bar(0);
        return 1;
    }
    if ((state & ControlMask) && (ks == XK_q || ks == XK_Q)) {
        sx_window_close(w);
        return 1;
    }
    return 0;
}

#define PORTRAIT 110                /* the portrait, pixels at scale 1 */

/* the general bar at the top: its height */
static int top_bar_h(void) { return sx_control_height(A.app); }   /* a menu bar: as tall as a control */

static void layout(SxWindow *w, void *d)
{
    (void) d;
    if (!A.send)                    /* sx_window_new lays out before the widgets are made */
        return;
    int p = pad(), ch = sx_control_height(A.app), gh = top_bar_h();
    int lh = log_height(A.log), H = w->h - lh;      /* the strip at the bottom; the rest above it */
    if (H < gh + sx_px(A.app, 200)) {   /* never so tall that the chat goes */
        log_set_rows(A.log, (w->h - gh - sx_px(A.app, 200)) / log_row_height(A.log));
        lh = log_height(A.log);
        H = w->h - lh;
    }
    sx_widget_place(A.log, 0, H, w->w, lh);
    sx_widget_place(A.log_grip, 0, H - sx_px(A.app, 4), w->w, sx_px(A.app, 8));
    /* the general bar: personas left, slynxsys's AI settings right */
    int bw, bh;                     /* its icons fill it: no padding but their own 2 px */
    {                               /* from the left, each as wide as its icon and name */
        SxWidget *top[] = { A.menu, A.writing, A.agent, A.settings, A.stopall };
        int tx = p - sx_px(A.app, MENU_PAD);    /* the first icon in line with what's under it */
        if (tx < 0)
            tx = 0;
        for (int i = 0; i < 5; i++) {
            sx_widget_size(top[i], &bw, &bh);
            sx_widget_place(top[i], tx, 0, bw, gh);
            tx += bw;
        }
    }
    /* the persona list, under the general bar, when it's open */
    int cw = A.bar ? column_w() : 0, x = cw + p, rw = w->w - x - p;
    if (A.bar) {
        sx_widget_place(A.add, p, H - p - ch, column_w() - 2 * p, ch);
        sx_widget_place(A.list, p, gh + p, column_w() - 2 * p, H - gh - 3 * p - ch);
    }
    /* the persona: the portrait at the right; its name and buttons, its model under them */
    int y0 = gh + p, ps = sx_px(A.app, PORTRAIT), px = w->w - p - ps;
    sx_widget_place(A.portrait, px, y0, ps, ps);
    int bx = px - p;                /* the buttons from the right, before the portrait */
    sx_widget_show(A.del, A.np && A.chosen && *A.files[A.cur]);     /* once the chat has a file */
    /* placed from the right: so they read Edit, New chat, Delete, Chats, Jobs, Knowledge */
    SxWidget *btn[] = { A.know, A.clock, A.hist, A.del, A.fresh, A.edit };
    for (int i = 0; i < 6 && A.chosen; i++) {
        if (!btn[i]->visible)
            continue;
        sx_widget_size(btn[i], &bw, &bh);
        if (bw < ch)
            bw = ch;
        bx -= bw;
        sx_widget_place(btn[i], bx, y0, bw, ch);
        bx -= p;
    }
    int tw, th;
    sx_widget_size(A.title, &tw, &th);
    if (tw > bx - x)
        tw = bx - x;
    sx_widget_place(A.title, x, y0 + (ch - th) / 2, tw, th);
    if (A.chat_title && A.chat_title->visible) {    /* the chat's title beside it */
        int cx = x + tw + p, cw = bx - p - cx;
        if (cw > sx_px(A.app, 420))
            cw = sx_px(A.app, 420);
        sx_widget_place(A.chat_title, cx, y0, cw > 0 ? cw : 0, ch);
    }
    int my = y0 + ch + p, mh = sx_font_height(A.app->font_small);
    int dw = sx_px(A.app, 260), mbw, mbh, rx = px - p, nw, nh;
    sx_widget_size(A.mdrop, &nw, &nh);  /* as wide as the longest model's name */
    if (nw > dw)
        dw = nw;
    sx_widget_size(A.mbutton, &mbw, &mbh);
    if (mbw < sx_px(A.app, 80))
        mbw = sx_px(A.app, 80);
    {                               /* the meter and Summarise: the row's right end, before the portrait */
        int mw, mh2, smw, smh;
        if (A.summarise->visible) {
            sx_widget_size(A.summarise, &smw, &smh);
            rx -= smw;
            sx_widget_place(A.summarise, rx, my, smw, ch);
            rx -= p;
        }
        if (A.meter->visible) {
            sx_widget_size(A.meter, &mw, &mh2);
            rx -= mw;
            sx_widget_place(A.meter, rx, my + (ch - mh2) / 2, mw, mh2);
            rx -= p;
        }
    }
    if (x + dw + p + mbw + p > rx)  /* tight (the persona bar open): the model's list gives way */
        dw = rx - p - mbw - p - x;
    if (dw < sx_px(A.app, 140))
        dw = sx_px(A.app, 140);
    sx_widget_place(A.mdrop, x, my, dw, ch);
    sx_widget_place(A.mbutton, x + dw + p, my, mbw, ch);
    int lx = x + dw + p + mbw + p;
    sx_widget_place(A.model, lx, my + (ch - mh) / 2, rx - lx > 0 ? rx - lx : 0, mh);
    int top = my + ch + p;
    if (top < y0 + ps + p)
        top = y0 + ps + p;
    int iw, ih, sw, sh;
    sx_widget_size(A.input, &iw, &ih);          /* its 3 rows */
    sx_widget_size(A.send, &sw, &sh);
    if (sw < sx_px(A.app, 90))
        sw = sx_px(A.app, 90);
    /* the bottom row: the chat's tools left, Send right; the field the whole width above it */
    int ry = H - p - ch, tx = x;
    sx_widget_place(A.send, w->w - p - sw, ry, sw, ch);
    {
        int cw2, chh;
        sx_widget_size(A.clip, &cw2, &chh);
        sx_widget_place(A.clip, w->w - p - sw - p - cw2, ry + (ch - chh) / 2, cw2, chh);
        int mw, mh;                 /* 🎤 left of it */
        sx_widget_size(A.mic, &mw, &mh);
        sx_widget_place(A.mic, w->w - p - sw - p - cw2 - p - mw, ry + (ch - mh) / 2, mw, mh);
    }
    for (int k = 0; k < 4; k++) {
        int pw, ph;
        sx_widget_size(A.tool_btn[k], &pw, &ph);
        sx_widget_place(A.tool_btn[k], tx, ry + (ch - ph) / 2, pw, ph);
        tx += pw + p;
        if ((k == 1 || k == 2) && A.from_drop[k - 1]->visible) {   /* Pictures / Voice: where */
            int fw = sx_px(A.app, 110);
            sx_widget_place(A.from_drop[k - 1], tx - p / 2, ry, fw, ch);
            tx += fw + p;
        }
    }
    int ddw = sx_px(A.app, 130);
    sx_widget_place(A.len_drop, tx + p, ry, ddw, ch);
    sx_widget_place(A.style_drop, tx + 2 * p + ddw, ry, ddw, ch);

    H = ry;                         /* the field and the chat above the row */
    {                               /* it grows with its rows (wrapped), up to the chat's top */
        int rows = sx_textbox_rows_for(A.input, rw), want = ih;
        if (rows > 3)
            want = ih + (rows - 3) * sx_textbox_row_height(A.input);
        if (A.input_h > want)       /* dragged taller: that wins */
            want = A.input_h;
        else if (A.input_h && rows <= 3)
            want = A.input_h;       /* dragged smaller than 3 rows */
        int most = H - p - (top + sx_px(A.app, 80));
        ih = want < most ? want : most > sx_px(A.app, 40) ? most : sx_px(A.app, 40);
    }
    int iy = H - p - ih, gp = sx_px(A.app, 8);
    sx_widget_place(A.input, x, iy, rw, ih);
    if (A.attach_lbl->visible) {    /* the picture going along: above the field, the chat gives way */
        int aw, ah;
        sx_widget_size(A.attach_lbl, &aw, &ah);
        if (aw > rw)
            aw = rw;
        iy -= ah + p;
        sx_widget_place(A.attach_lbl, x, iy + p / 2, aw, ah);
    }
    sx_widget_place(A.grip, x, iy - gp, rw, gp);     /* its top edge: drag it */
    for (int i = 0; i < A.np; i++)
        sx_widget_place(A.chats[i], x, top, rw, iy - p - top);
}

static void paint(SxWindow *w, SxCanvas *c, void *d)
{
    (void) d;
    SxTheme *t = &A.app->theme;
    int H = w->h - (A.log ? log_height(A.log) : 0), gh = top_bar_h();
    sx_fill(c, &t->bg, 0, 0, w->w, w->h);
    /* the menu bar at the top: the window's own background, nothing drawn of its own */
    if (A.bar)
        sx_fill(c, &t->sidebar, 0, gh, column_w(), H - gh);
}

/* ---- aicove --open persona/chat (a job's notice clicked): one AIcove opens it ----
 * The one that runs listens on $XDG_RUNTIME_DIR/aicove.sock; a second one only hands the line
 * over and is gone. */
static void sock_path(char *out, size_t n)
{
    const char *run = getenv("XDG_RUNTIME_DIR");
    if (run && *run)
        snprintf(out, n, "%s/aicove.sock", run);
    else
        snprintf(out, n, "/tmp/aicove-%u.sock", (unsigned) getuid());
}

static int hand_over(const char *what)     /* 1: the running one has it */
{
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    sock_path(a.sun_path, sizeof a.sun_path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return 0;
    int ok = connect(fd, (struct sockaddr *) &a, sizeof a) == 0;
    if (ok) {
        size_t k = strlen(what);
        ok = write(fd, what, k) == (ssize_t) k && write(fd, "\n", 1) == 1;
    }
    close(fd);
    return ok;
}

static void open_line(const char *line)     /* "persona/chat.txt" */
{
    char pj[400];
    snprintf(pj, sizeof pj, "%s", line);
    sx_trim(pj);
    char *slash = strchr(pj, '/');
    if (!slash || strchr(slash + 1, '/') || strstr(slash + 1, ".."))
        return;
    *slash = 0;
    chat_chosen(pj, slash + 1);
    sx_window_present(A.win);
}

static void sock_ready(SxApp *app, void *data)
{
    (void) app;
    int lfd = (int) (intptr_t) data;
    int fd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
    if (fd < 0)
        return;
    struct timeval tv = { 1, 0 };                   /* a line, at once; never waited for long */
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    char line[400];
    ssize_t k = read(fd, line, sizeof line - 1);
    close(fd);
    if (k > 0) {
        line[k] = 0;
        open_line(line);
    }
}

static void listen_for_opens(void)
{
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    sock_path(a.sun_path, sizeof a.sun_path);
    int probe = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (probe >= 0 && connect(probe, (struct sockaddr *) &a, sizeof a) == 0) {
        close(probe);                   /* another AIcove listens: it keeps doing it */
        return;
    }
    if (probe >= 0)
        close(probe);
    unlink(a.sun_path);                 /* one left behind */
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return;
    if (bind(fd, (struct sockaddr *) &a, sizeof a) || listen(fd, 4) || !sx_watch(A.app, fd, sock_ready, (void *) (intptr_t) fd))
        close(fd);
}

/* ---- for the Writing window (app.h) ---- */

const char *app_running(void)
{
    return A.running;
}

int app_starting(void)
{
    return A.starting >= 0 || A.start_next >= 0;
}

int app_n_ctx(void)
{
    return A.n_ctx;
}

char *app_persona_text(const Persona *p)
{
    char *t = memories_for(p);
    if (t)
        sx_trim(t);
    return t;
}

void app_controls(SxJson *req, const Persona *p, int style, int think)
{
    persona_settings_to(p, A.running, req);
    never_to(req, A.running);
    app_style(req, style);
    SxJson *kw = sx_json_new_object();
    sx_json_set(kw, "enable_thinking", sx_json_new_bool(think != 0));
    sx_json_set(req, "chat_template_kwargs", kw);
}

int app_start_for(const Persona *p, char *why, size_t n)
{
    if (app_starting()) {
        snprintf(why, n, "%s", _("A model is starting already."));
        return -1;
    }
    int pick = -1;
    if (p && *p->models) {           /* its own: the first of its models slynxsys has */
        char list[512];
        snprintf(list, sizeof list, "%s", p->models);
        for (char *save = NULL, *one = strtok_r(list, ",", &save); one && pick < 0; one = strtok_r(NULL, ",", &save)) {
            sx_trim(one);
            for (int i = 0; i < A.nl && pick < 0; i++)
                if (!strcasecmp(A.l[i].id, one))
                    pick = i;
        }
    }
    if (pick < 0 && n_entries())
        pick = sx_dropdown_get(A.mdrop);
    if (pick < 0 || pick >= n_entries()) {
        snprintf(why, n, "%s", _("No model to start (Settings → Models)."));
        return -1;
    }
    start_now(pick);
    if (app_starting())
        return 0;
    snprintf(why, n, "%s", _("the model couldn't be started (the chat window says why)"));
    return -1;
}

int main(int argc, char **argv)
{
    sx_language_init();
    if (argc > 1 && !strcmp(argv[1], "--choose"))   /* AIcove as its own file chooser (chooser.c) */
        return chooser_main(argc, argv);
    if (argc > 1 && !strcmp(argv[1], "--askpass"))  /* ssh's password question (askpass.c) */
        return askpass_main(argc, argv);
    if (argc > 2 && !strcmp(argv[1], "--ai")) {     /* another machine asks for its models (over ssh) */
        const char *what = argv[2];
        char msg[600] = "";
        if (!strcmp(what, "info")) {
            char *json = remote_info_json();
            printf("%s\n", json ? json : "{}");
            free(json);
            return 0;
        }
        int keep = argc > 3 && !strcmp(argv[3], "--keep"), at = 3 + keep;
        if (at < argc && (!strcmp(what, "start") || !strcmp(what, "stop"))) {
            int ok = !strcmp(what, "start") ? remote_local_start(argv[at], !keep, msg, sizeof msg)
                                            : remote_local_stop(argv[at], msg, sizeof msg);
            printf("%s\n", msg);
            return ok ? 0 : 1;
        }
        fprintf(stderr, "usage: aicove --ai info | start [--keep] ID | stop ID\n");
        return 1;
    }
    if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
        printf("usage: aicove                 chat with your personas (~/AIcove/personas)\n"
               "       aicove --job P/J       run persona P's job J now, without a window (cron does)\n"
               "       aicove --open P/CHAT   open persona P's saved chat (in the AIcove that runs)\n"
               "       aicove --cron-sync     write the jobs into your crontab again\n"
               "       aicove --choose file|folder|save START [NAME]   pick one; its path on stdout\n");
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "--job")) {     /* no window: cron runs this */
        char pj[300];
        snprintf(pj, sizeof pj, "%s", argv[2]);
        char *slash = strchr(pj, '/');
        if (!slash) {
            fprintf(stderr, "aicove: --job persona/job\n");
            return 2;
        }
        *slash = 0;
        return job_run(pj, slash + 1);
    }
    const char *open_this = NULL;
    if (argc > 2 && !strcmp(argv[1], "--open")) {   /* a chat: to the AIcove that runs, else here */
        if (hand_over(argv[2]))
            return 0;
        open_this = argv[2];
    }
    if (argc > 1 && !strcmp(argv[1], "--cron-sync")) {
        char msg[200];
        int err = jobs_cron_sync(msg, sizeof msg);
        printf("%s\n", msg);
        return err ? 1 : 0;
    }
    A.app = sx_open();
    if (!A.app)
        return 1;
    A.np = personas_load(&A.p);
    A.names = calloc((size_t) (A.np ? A.np : 1), sizeof *A.names);
    A.chats = calloc((size_t) (A.np ? A.np : 1), sizeof *A.chats);
    for (int i = 0; i < A.np; i++)
        A.names[i] = A.p[i].name;
    /* 1243 x 1529 (as on a 2560 x 1600 screen), never bigger than the screen */
    int k = sx_px(A.app, 1000), ww = 1243, wh = 1529;
    int sw = DisplayWidth(A.app->dpy, A.app->screen) * 1000 / k, sh = (DisplayHeight(A.app->dpy, A.app->screen) - 40) * 1000 / k;
    A.win = sx_window_new_named(A.app, "main", "AIcove", ww < sw ? ww : sw, wh < sh ? wh : sh, 560, 380, paint, layout, NULL);
    sx_window_main(A.win);
    A.win->on_key = on_key;
    A.files = calloc((size_t) (A.np ? A.np : 1), sizeof *A.files);
    A.tools = calloc((size_t) (A.np ? A.np : 1), sizeof *A.tools);
    A.list = plist_new(A.win);
    list_fill(-1);                  /* nobody chosen yet */
    sx_widget_on_change(A.list, list_changed, NULL);
    plist_on_action(A.list, row_action, NULL);
    plist_on_menu(A.list, list_menu, NULL);
    plist_on_move(A.list, list_moved, NULL);
    A.add = sx_button_new(A.win, _("+ New"), SX_BUTTON_NORMAL);
    sx_widget_on_change(A.add, add_clicked, NULL);
    A.title = sx_label_new(A.win, A.np ? _("Choose a persona") : _("No personas"), SX_LABEL_HEADING);
    A.chat_title = sx_entry_new(A.win, "", _("Untitled chat (a title: type, Enter)"));
    sx_widget_on_change(A.chat_title, title_entered, NULL);
    sx_widget_show(A.chat_title, 0);
    A.menu = menu_item(A.win, "avatar-default", _("Personas"), _("Your personas: show or hide the list"));
    sx_widget_on_change(A.menu, menu_clicked, NULL);
    A.edit = icon_named(icon_button(A.win, "document-edit", _("Edit this persona")), _("Edit"));
    sx_widget_on_change(A.edit, edit_clicked, NULL);
    A.settings = menu_item(A.win, "configure", _("Settings"), _("Models, machines, pictures, voice, search, never write"));
    A.agent = menu_item(A.win, "system-run", _("Jobs"), _("Every persona's jobs"));
    A.writing = menu_item(A.win, "accessories-text-editor", _("Writing"), _("Stories, chapter by chapter"));
    sx_widget_on_change(A.writing, writing_clicked, NULL);
    sx_widget_on_change(A.agent, agent_clicked, NULL);
    A.clock = icon_named(icon_button(A.win, "appointment-soon", _("This persona's jobs")), _("Jobs"));
    sx_widget_on_change(A.clock, clock_clicked, NULL);
    sx_widget_on_change(A.settings, settings_clicked, NULL);
    A.stopall = menu_item(A.win, "media-playback-stop", _("Stop all"),
                          _("The model and every helper marked for it (pictures, voice …)"));
    sx_widget_on_change(A.stopall, stopall_clicked, NULL);
    A.hist = icon_named(icon_button(A.win, "text-x-log", _("This persona's saved chats")), _("Chats"));
    A.know = icon_named(icon_button(A.win, "folder-documents", _("Knowledge")), _("Knowledge"));
    sx_widget_on_change(A.know, know_clicked, NULL);
    sx_widget_on_change(A.hist, hist_clicked, NULL);
    A.portrait = face_new(A.win, PORTRAIT);
    A.log = log_new(A.win, 3);
    A.log_grip = grip_new(A.win);
    ((Grip *) A.log_grip)->strip = 1;
    {
        char path[1100];
        const char *c = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
        if (c && *c == '/')
            snprintf(path, sizeof path, "%s/aicove/llama-server.log", c);
        else
            snprintf(path, sizeof path, "%s/.cache/aicove/llama-server.log", home ? home : "");
        log_follow(A.log, path);
    }
    tell(_("AIcove started"));
    sx_widget_on_change(A.portrait, portrait_clicked, NULL);
    A.bar = 1;                      /* open at the start: choose who you talk to */
    A.model = sx_label_new(A.win, "", SX_LABEL_SMALL);
    A.starting = A.start_next = -1;
    A.answer_model = -1;
    static const char *const NONE[] = { "" };
    A.mdrop = sx_dropdown_new(A.win, NONE, 0, -1);
    sx_widget_on_change(A.mdrop, mdrop_changed, NULL);
    A.mbutton = sx_button_new(A.win, _("Start"), SX_BUTTON_NORMAL);
    sx_widget_on_change(A.mbutton, mbutton_clicked, NULL);
    load_models();
    A.fresh = icon_named(icon_button(A.win, "list-add", _("New chat")), _("New chat"));
    sx_widget_on_change(A.fresh, fresh_clicked, NULL);
    A.del = icon_named(icon_button(A.win, "edit-delete", _("Delete this chat")), _("Delete"));
    sx_widget_on_change(A.del, del_clicked, NULL);
    history_on_deleted(history_deleted);
    for (int i = 0; i < A.np; i++) {
        char empty[300];
        snprintf(empty, sizeof empty, _("Say hello to %s."), A.p[i].name);
        A.chats[i] = chat_new(A.win, empty);
        chat_set_dir(A.chats[i], A.p[i].dir);
        chat_listen(A.chats[i], *A.p[i].voice != 0);
        chat_on_picture(A.chats[i], picture_icon, NULL);
        chat_on_action(A.chats[i], msg_action, NULL);
        chat_on_remember(A.chats[i], remember, NULL);
        sx_widget_show(A.chats[i], 0);     /* shown once its persona is chosen */
    }
    A.grip = grip_new(A.win);
    A.input = sx_textbox_new(A.win, "", 3);
    sx_textbox_wrap(A.input, 1);    /* long messages go on in the next row */
    sx_widget_on_change(A.input, input_changed, NULL);
    A.send = sx_button_new(A.win, _("Send"), SX_BUTTON_ACCENT);
    const char *tnames[4] = { _("Web"), _("Pictures"), _("Voice"), _("Thinking") };
    for (int k = 0; k < 4; k++) {
        A.tool_btn[k] = pill_new(A.win, tnames[k]);
        sx_widget_on_change(A.tool_btn[k], tool_clicked, (void *) (intptr_t) k);
    }
    for (int k = 0; k < 2; k++) {
        const char *here[1] = { _("here") };
        A.from_drop[k] = sx_dropdown_new(A.win, here, 1, 0);
        sx_widget_on_change(A.from_drop[k], from_changed, (void *) (intptr_t) k);
        sx_widget_show(A.from_drop[k], 0);
    }
    const char *lens[4] = { _("Length"), _("Short"), _("Medium"), _("Long") };
    const char *styles[4] = { _("Style"), _("Factual"), _("Creative"), _("Story") };
    A.len_drop = sx_dropdown_new(A.win, lens, 4, 0);
    sx_widget_on_change(A.len_drop, length_changed, NULL);
    A.style_drop = sx_dropdown_new(A.win, styles, 4, 0);
    sx_widget_on_change(A.style_drop, style_changed, NULL);
    sx_widget_on_change(A.send, send_clicked, NULL);
    A.clip = icon_button(A.win, "image-x-generic", _("A picture with your message (a model with eyes sees it). "
                                                     "Pasting or dropping one works too."));
    sx_widget_on_change(A.clip, clip_clicked, NULL);
    A.mic = icon_button(A.win, "music-microphone", _("Hold to talk; let go and your words land in the field "
                                                       "(Settings → Listen)"));
    A.mic->cls = &MIC;
    A.attach_lbl = sx_button_new(A.win, "", SX_BUTTON_NORMAL);
    sx_widget_on_change(A.attach_lbl, attach_removed, NULL);
    sx_widget_show(A.attach_lbl, 0);
    sx_window_take_drops(A.win, dropped, NULL);
    A.meter = meter_new(A.win);
    A.summarise = sx_button_new(A.win, _("Summarise"), SX_BUTTON_NORMAL);
    sx_widget_on_change(A.summarise, summarise_clicked, NULL);
    sx_widget_show(A.summarise, 0);
    if (!A.np) {
        char dir[1024], t[1300];
        personas_dir(dir, sizeof dir);
        snprintf(t, sizeof t, _("No personas in %s"), dir);
        sx_label_set(A.model, t);
        sx_widget_disable(A.send, 1);
    } else {                        /* the top one of the bar, a new chat: talk, or choose another */
        plist_set(A.list, 0);
        pick(0);
    }
    show_chosen();
    update_button();
    sx_window_relayout(A.win);
    sx_window_focus(A.win, A.input);
    check_model();
    listen_for_opens();
    if (open_this)
        open_line(open_this);
    sx_main(A.app);
    if (A.stream)
        stream_stop(A.stream);
    personas_free(A.p, A.np);
    free(A.names);
    free(A.chats);
    free(A.files);
    free(A.tools);
    return 0;
}
