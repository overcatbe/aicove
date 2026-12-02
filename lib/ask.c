/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* sx_ask: a question in a small window: the text, a row of buttons on the right (the last one is
 * the main one, Enter's). Escape and the window's × answer 0, so a dialog puts Cancel first.
 * Destructive questions: the safe button is Enter's, never the one that throws work away.
 *
 *   sx_ask_full(…, &opts, answer, data)  everything the others are made of (millerSX's own copy
 *                     went into it, 26 Nov): a field (value, select_to), a tick box under the text
 *                     (tick), danger (the last button red and the keyboard on the first: Enter alone
 *                     never deletes), esc_minus (Escape and × answer -1, not the first button: for a
 *                     question whose first button isn't Cancel, "Skip" in Put back)
 *   answer(button, text, ticked, data)    once; text "" without a field */
#include "slynx.h"
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <stdlib.h>
#include <string.h>

#define MAX_BUTTONS 8

typedef struct {
    SxWindow *win;
    SxWidget *para, *btn[MAX_BUTTONS], *entry, *check;
    int n, answered, closed;            /* closed: what Escape and × answer */
    SxAskAnswer answer;
    void *data;
    /* the plain forms' callbacks (sx_ask, sx_ask_text), answered through these */
    int secret;                         /* the field is a password (SxAskOpts.secret) */
    SxSuggest *suggest;                 /* SxAskOpts.suggest: freed with the question */
    void (*plain)(int button, void *data);
    void (*with_text)(int button, const char *text, void *data);
} Ask;

static void done(Ask *q, int button)
{
    if (q->answered)
        return;
    q->answered = 1;
    char *t = strdup(q->entry ? sx_entry_get(q->entry) : "");
    int ticked = q->check && sx_check_get(q->check);
    if (q->answer)
        q->answer(button, t ? t : "", ticked, q->data);
    if (t && q->secret) {               /* a password: not left in memory (the field wipes its own) */
        explicit_bzero(t, strlen(t));
        sx_entry_set(q->entry, "");
    }
    free(t);
    sx_window_close(q->win);
}

static void entered(SxWidget *w, void *data)
{
    (void) w;
    Ask *q = data;
    done(q, q->n - 1);                  /* Enter in the field: the last button */
}

static void clicked(SxWidget *w, void *data)
{
    Ask *q = data;
    for (int i = 0; i < q->n; i++)
        if (q->btn[i] == w)
            done(q, i);
}

static int key(SxWindow *w, KeySym ks, unsigned state, void *data)
{
    (void) w; (void) state;
    Ask *q = data;
    if (ks == XK_Escape) {
        done(q, q->closed);
        return 1;
    }
    /* a field with suggestions is live (they follow every key), so its on_change is theirs, not
     * Enter's: Enter is seen here instead */
    if (q->suggest && (ks == XK_Return || ks == XK_KP_Enter)) {
        done(q, q->n - 1);
        return 1;
    }
    return 0;
}

static void layout(SxWindow *w, void *data)
{
    Ask *q = data;
    if (!q->btn[q->n - 1])
        return;
    SxApp *a = w->app;
    int pad = sx_px(a, 16), ch = sx_control_height(a), x = w->w - pad, y = pad;
    int ph = q->entry || q->check ? sx_para_height(q->para, w->w - 2 * pad) : w->h - 3 * pad - ch;
    sx_widget_place(q->para, pad, y, w->w - 2 * pad, ph);
    y += ph + pad / 2;
    if (q->entry) {
        sx_widget_place(q->entry, pad, y, w->w - 2 * pad, ch);
        y += ch + pad / 2;
    }
    if (q->check) {
        int cw, chh;
        sx_widget_size(q->check, &cw, &chh);
        sx_widget_place(q->check, pad, y, cw, chh);
    }
    for (int i = q->n - 1; i >= 0; i--) {
        int bw, bh;
        sx_widget_size(q->btn[i], &bw, &bh);
        x -= bw;
        sx_widget_place(q->btn[i], x, w->h - pad - ch, bw, ch);
        x -= sx_px(a, 8);
    }
}

static void gone(SxWindow *w, void *data)
{
    (void) w;
    Ask *q = data;
    if (!q->answered) {                 /* closed by its × */
        q->answered = 1;
        if (q->answer)
            q->answer(q->closed, "", 0, q->data);
    }
    if (q->suggest)
        sx_suggest_free(q->suggest);
    free(q);
}

SxWindow *sx_ask_full(SxApp *app, SxWindow *parent, const char *title, const char *text, const char *const *buttons,
                      int n, const SxAskOpts *o, SxAskAnswer answer, void *data)
{
    static const SxAskOpts NONE = { 0 };
    if (!o)
        o = &NONE;
    Ask *q = calloc(1, sizeof *q);
    q->n = n < 1 ? 1 : n > MAX_BUTTONS ? MAX_BUTTONS : n;
    q->answer = answer;
    q->data = data;
    q->closed = o->esc_minus ? -1 : 0;
    /* wide enough for the buttons; the text wraps; taller for a field and a tick box */
    int bw_sum = 0;
    for (int i = 0; i < q->n; i++)
        bw_sum += sx_text_width(app, app->font, sx_tr(buttons[i])) + 2 * sx_px(app, app->theme.padding) + sx_px(app, 8);
    double sc = app->scale > 0 ? app->scale : 1;
    int w = (int) (bw_sum / sc) + 40, h = 150 + (o->value ? 44 : 0) + (o->tick ? 36 : 0);
    if (w < 420)
        w = 420;
    if (strlen(text) > 160 && w < 520)  /* a long explanation reads better a little wider */
        w = 520;
    q->win = sx_window_new(app, title, w, h, 320, h - 20, NULL, NULL, q);
    if (parent)
        XSetTransientForHint(app->dpy, q->win->win, parent->win);
    q->para = sx_para_new(q->win, text, SX_LABEL_NORMAL);
    if (o->value) {
        q->entry = sx_entry_new(q->win, o->value, "");
        sx_entry_select(q->entry, 0, o->select_to);
        if (o->secret) {
            sx_entry_secret(q->entry, 1);
            q->secret = 1;
        }
        if (o->suggest && o->n_suggest > 0) {   /* the list goes with the window, its words with q */
            q->suggest = sx_suggest_new(q->win, o->suggest, o->n_suggest);
            sx_suggest_attach(q->suggest, q->entry, NULL, NULL);
        } else {
            sx_widget_on_change(q->entry, entered, q);  /* with suggestions: Enter in key() */
        }
    }
    if (o->tick)
        q->check = sx_check_new(q->win, o->tick, 0);
    for (int i = 0; i < q->n; i++) {
        int style = i < q->n - 1 ? SX_BUTTON_NORMAL : o->danger || o->red ? SX_BUTTON_DANGER : SX_BUTTON_ACCENT;
        q->btn[i] = sx_button_new(q->win, sx_tr(buttons[i]), style);   /* N_() at the caller is enough */
        sx_widget_on_change(q->btn[i], clicked, q);
    }
    {   /* the guess above from the text widths can fall short (five buttons: Ctrl+Alt+Delete's):
         * as wide as the buttons really are, with the gaps and the edges */
        int need = 2 * sx_px(app, 16), bw, bh;
        for (int i = 0; i < q->n; i++) {
            sx_widget_size(q->btn[i], &bw, &bh);
            need += bw + (i ? sx_px(app, 8) : 0);
        }
        if (need > q->win->w) {
            XResizeWindow(app->dpy, q->win->win, (unsigned) need, (unsigned) q->win->h);
            q->win->w = need;
        }
    }
    {   /* as tall as its text needs (millerX 0.8.6's warnings are longer than 150 px allow) */
        int pad = sx_px(app, 16), ch = sx_control_height(app), wpx = sx_px(app, w);
        int need = pad + sx_para_height(q->para, wpx - 2 * pad) + pad / 2 + (q->entry ? ch + pad / 2 : 0) +
                   (q->check ? sx_px(app, 36) : 0) + ch + pad;
        if (need > sx_px(app, h)) {
            XSizeHints hints = { .flags = PMinSize, .min_width = sx_px(app, 320), .min_height = need };
            XSetWMNormalHints(app->dpy, q->win->win, &hints);
            XResizeWindow(app->dpy, q->win->win, (unsigned) wpx, (unsigned) need);
            q->win->h = need;
        }
    }
    q->win->on_key = key;
    q->win->on_destroy = gone;
    q->win->layout = layout;
    sx_window_relayout(q->win);
    sx_window_focus(q->win, q->entry ? q->entry : o->danger ? q->btn[0] : q->btn[q->n - 1]);
    return q->win;
}

/* the plain forms */
static void plain_answer(int button, const char *text, int ticked, void *data)
{
    (void) ticked;
    Ask *q = data;                      /* only its callback and data are used here */
    if (q->with_text)
        q->with_text(button, text, q->data);
    else if (q->plain)
        q->plain(button, q->data);
    free(q);
}

void sx_ask(SxApp *app, SxWindow *parent, const char *title, const char *text, const char *const *buttons, int n,
            void (*answer)(int button, void *data), void *data)
{
    Ask *carry = calloc(1, sizeof *carry);
    carry->plain = answer, carry->data = data;
    sx_ask_full(app, parent, title, text, buttons, n, NULL, plain_answer, carry);
}

void sx_ask_text(SxApp *app, SxWindow *parent, const char *title, const char *text, const char *value, int select_to,
                 const char *const *buttons, int n, void (*answer)(int button, const char *text, void *data), void *data)
{
    Ask *carry = calloc(1, sizeof *carry);
    carry->with_text = answer, carry->data = data;
    SxAskOpts o = { .value = value ? value : "", .select_to = select_to };
    sx_ask_full(app, parent, title, text, buttons, n, &o, plain_answer, carry);
}
