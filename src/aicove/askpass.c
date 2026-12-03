/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* aicove --askpass PROMPT: ssh's question (a machine's password, when Settings → Machines copies
 * AIcove's key there) in a small window of AIcove's; the answer goes to stdout for ssh, nothing
 * when cancelled (exit 1). ssh runs it through SSH_ASKPASS; the password is never kept: the field
 * is wiped, nothing is written anywhere. */
#define _GNU_SOURCE
#include "slynx.h"
#include "askpass.h"
#include <stdio.h>

static struct {
    SxWindow *win;
    SxWidget *prompt, *note, *field, *cancel, *ok;
    int done;
} A;

static void on_ok(SxWidget *w, void *d)
{
    (void) w; (void) d;
    const char *p = sx_entry_get(A.field);
    fputs(p, stdout);
    fputc('\n', stdout);
    fflush(stdout);
    A.done = 1;
    sx_entry_set(A.field, "");
    sx_window_close(A.win);
}

static void on_cancel(SxWidget *w, void *d)
{
    (void) w; (void) d;
    sx_entry_set(A.field, "");
    sx_window_close(A.win);
}

static void paint(SxWindow *w, SxCanvas *c, void *data)
{
    (void) data;
    sx_fill(c, &w->app->theme.bg, 0, 0, w->w, w->h);
}

static void layout(SxWindow *w, void *data)
{
    (void) data;
    SxApp *a = w->app;
    int pad = sx_px(a, a->theme.padding), ch = sx_control_height(a), bw, bh;
    int x = 2 * pad, right = w->w - 2 * pad, y = 2 * pad;
    sx_widget_size(A.prompt, &bw, &bh);
    sx_widget_place(A.prompt, x, y, right - x, bh);
    y += bh + pad;
    sx_widget_place(A.field, x, y, right - x, ch);
    y += ch + pad;
    sx_widget_size(A.note, &bw, &bh);
    sx_widget_place(A.note, x, y, right - x, bh);
    int by = w->h - 2 * pad - ch;
    sx_widget_size(A.ok, &bw, &bh);
    int bx = right - bw;
    sx_widget_place(A.ok, bx, by, bw, ch);
    sx_widget_size(A.cancel, &bw, &bh);
    bx -= pad + bw;
    sx_widget_place(A.cancel, bx, by, bw, ch);
}

int askpass_main(int argc, char **argv)
{
    SxApp *app = sx_open();
    if (!app)
        return 1;
    /* TRANSLATORS: the title of the window that asks for another machine's password (ssh) */
    A.win = sx_window_new(app, _("AIcove: password"), 500, 200, 400, 190, paint, NULL, NULL);
    char text[400];
    snprintf(text, sizeof text, "%s", argc > 2 ? argv[2] : _("Password:"));
    sx_trim(text);
    A.prompt = sx_label_new(A.win, text, SX_LABEL_NORMAL);
    A.note = sx_label_new(A.win, _("Asked once, to put AIcove's key there. It isn't kept anywhere."), SX_LABEL_DIM);
    A.field = sx_entry_new(A.win, "", NULL);
    sx_entry_secret(A.field, 1);
    sx_widget_on_change(A.field, on_ok, NULL);          /* Enter */
    A.cancel = sx_button_new(A.win, _("Cancel"), SX_BUTTON_NORMAL);
    A.ok = sx_button_new(A.win, _("OK"), SX_BUTTON_ACCENT);
    sx_widget_on_change(A.cancel, on_cancel, NULL);
    sx_widget_on_change(A.ok, on_ok, NULL);
    A.win->layout = layout;
    sx_window_focus(A.win, A.field);
    sx_window_relayout(A.win);
    sx_main(app);
    sx_close(app);
    return A.done ? 0 : 1;
}
