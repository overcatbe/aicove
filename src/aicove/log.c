/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The strip at the bottom: what's happening, the newest lines, in the monospace font like a terminal.
 * AIcove's own steps (starting a model, an answer and its speed, errors) with the time in front;
 * llama-server's own log lines (followed while its file grows) quieter, without their timestamps.
 * The last 400 lines are kept; the wheel scrolls back through them, right-click: Copy all.
 * Following the file costs one stat() a second; it's only read when it grew. */
#define _GNU_SOURCE
#include "log.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define KEEP 400

typedef struct {
    SxWidget base;
    int rows;
    char *line[KEEP];
    char server[KEEP];              /* the line came from llama-server's log (drawn quieter) */
    int n, first;                   /* a ring: n lines from first */
    int back;                       /* scrolled back this many lines (0: the newest) */
    XftFont *mono;
    char path[1100];                /* the file followed ("" none) */
    off_t at;                       /* read up to here */
    char partial[1024];             /* a line not ended yet */
    int timer;
} Log;

static XftFont *mono(Log *l)
{
    if (!l->mono) {
        const char *spec = sx_theme_get("font-mono");
        l->mono = sx_font_open(l->base.win->app, spec && *spec ? spec : "monospace");
        if (!l->mono)
            l->mono = l->base.win->app->font_small;
    }
    return l->mono;
}

static int pad(SxApp *a) { return sx_px(a, a->theme.padding > 0 ? a->theme.padding : 8); }

int log_height(SxWidget *w)
{
    Log *l = (Log *) w;
    return l->rows * sx_font_height(mono(l)) + pad(w->win->app);
}

int log_row_height(SxWidget *w)
{
    return sx_font_height(mono((Log *) w));
}

void log_set_rows(SxWidget *w, int rows)
{
    Log *l = (Log *) w;
    l->rows = rows < 1 ? 1 : rows > 60 ? 60 : rows;
    sx_widget_redraw(w);
}

static void push(Log *l, const char *text, int server)
{
    int i = (l->first + l->n) % KEEP;
    if (l->n == KEEP) {             /* full: the oldest goes */
        free(l->line[l->first]);
        l->first = (l->first + 1) % KEEP;
        l->n--;
        i = (l->first + l->n) % KEEP;
    }
    l->line[i] = strdup(text);
    l->server[i] = (char) server;
    l->n++;
    if (l->back)                    /* scrolled back: stay on the same lines */
        l->back++;
}

void log_add(SxWidget *w, const char *fmt, ...)
{
    Log *l = (Log *) w;
    char msg[900], line[1000];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char when[16];
    strftime(when, sizeof when, "%H:%M:%S", &tm);
    snprintf(line, sizeof line, "%s  %s", when, msg);
    push(l, line, 0);
    sx_widget_redraw(w);
}

/* a llama-server line: its own timestamp ("0.05.020.538 I ") left out */
static void server_line(Log *l, const char *s)
{
    const char *p = s;
    while (*p && (*p == '.' || (*p >= '0' && *p <= '9')))
        p++;
    if (p > s && *p == ' ' && p[1] && p[2] == ' ')
        p += 3;
    else
        p = s;
    if (!*p)
        return;
    char line[1100];
    snprintf(line, sizeof line, "          %s", p);
    push(l, line, 1);
}

static void read_more(Log *l)
{
    struct stat st;
    if (!*l->path || stat(l->path, &st) != 0)
        return;
    if (st.st_size < l->at) {       /* started anew (the file was emptied): from its start */
        l->at = 0;
        *l->partial = 0;
    }
    if (st.st_size == l->at)
        return;
    FILE *f = fopen(l->path, "re");
    if (!f)
        return;
    if (fseeko(f, l->at, SEEK_SET) == 0) {
        char buf[8192];
        size_t got;
        while ((got = fread(buf, 1, sizeof buf, f)) > 0) {
            l->at += (off_t) got;
            for (size_t i = 0; i < got; i++) {
                size_t k = strlen(l->partial);
                if (buf[i] == '\n') {
                    server_line(l, l->partial);
                    *l->partial = 0;
                } else if (buf[i] != '\r' && k < sizeof l->partial - 1) {
                    l->partial[k] = buf[i];
                    l->partial[k + 1] = 0;
                }
            }
        }
    }
    fclose(f);
    sx_widget_redraw(&l->base);
}

static void tick(SxApp *app, void *data)
{
    Log *l = data;
    read_more(l);
    l->timer = sx_after(app, 1000, tick, l);
}

void log_follow(SxWidget *w, const char *path)
{
    Log *l = (Log *) w;
    snprintf(l->path, sizeof l->path, "%s", path);
    struct stat st;                 /* only what comes from now on */
    l->at = stat(path, &st) == 0 ? st.st_size : 0;
    if (!l->timer)
        l->timer = sx_after(w->win->app, 1000, tick, l);
}

void log_restart(SxWidget *w)
{
    Log *l = (Log *) w;
    l->at = 0;
    *l->partial = 0;
}

static void paint(SxWidget *w, SxCanvas *c)
{
    Log *l = (Log *) w;
    SxApp *a = w->win->app;
    SxTheme *t = &a->theme;
    sx_fill(c, &t->sidebar, w->x, w->y, w->w, w->h);
    XftFont *f = mono(l);
    int lh = sx_font_height(f), p = pad(a), y = w->y + p / 2;
    int show = l->n < l->rows ? l->n : l->rows;
    int from = l->n - show - l->back;
    if (from < 0)
        from = 0;
    for (int k = 0; k < show; k++) {
        int i = (l->first + from + k) % KEEP;
        char fit[1100];
        sx_text_fit(a, f, l->line[i], w->w - 2 * p, fit, sizeof fit);
        sx_text(c, f, l->server[i] ? &t->dim : &t->fg, w->x + p, y + k * lh, fit);
    }
}

static void size(SxWidget *w, int *width, int *height)
{
    *width = sx_px(w->win->app, 200);
    *height = log_height(w);
}

static int scroll(SxWidget *w, int x, int y, int dir)
{
    (void) x;
    (void) y;
    Log *l = (Log *) w;
    int most = l->n > l->rows ? l->n - l->rows : 0, was = l->back;
    l->back -= dir;                 /* the wheel up: further back */
    if (l->back < 0)
        l->back = 0;
    if (l->back > most)
        l->back = most;
    sx_widget_redraw(w);
    return l->back != was;
}

/* right-click: Copy all */
static void copy_all(SxMenu *m, int item, void *data)
{
    (void) m;
    (void) item;
    Log *l = data;
    size_t total = 1;
    for (int k = 0; k < l->n; k++)
        total += strlen(l->line[(l->first + k) % KEEP]) + 1;
    char *all = malloc(total), *o = all;
    if (!all)
        return;
    for (int k = 0; k < l->n; k++) {
        const char *s = l->line[(l->first + k) % KEEP];
        size_t n = strlen(s);
        memcpy(o, s, n);
        o += n;
        *o++ = '\n';
    }
    *o = 0;
    sx_clip_set(l->base.win->app, all, 0);
    free(all);
}

static void menu_done(SxMenu *m, void *data)
{
    (void) data;
    sx_menu_free(m);
}

static void press(SxWidget *w, int x, int y, int button)
{
    (void) x;
    (void) y;
    if (button != 3)
        return;
    SxMenu *m = sx_menu_new(w->win->app);
    sx_menu_add(m, _("Copy all"), copy_all, w);
    sx_menu_on_done(m, menu_done, NULL);
    sx_menu_popup_at_pointer(m, 1);
}

static void destroy(SxWidget *w)
{
    Log *l = (Log *) w;
    if (l->timer)
        sx_after_cancel(w->win->app, l->timer);
    for (int k = 0; k < l->n; k++)
        free(l->line[(l->first + k) % KEEP]);
}

static const SxClass LOG = { .name = "log", .paint = paint, .size = size, .press = press, .scroll = scroll,
                             .destroy = destroy };

SxWidget *log_new(SxWindow *win, int rows)
{
    Log *l = calloc(1, sizeof *l);
    if (!l)
        return NULL;
    l->base.cls = &LOG;
    l->base.visible = 1;
    l->rows = rows;
    sx_window_add(win, &l->base);
    return &l->base;
}
