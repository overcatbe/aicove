/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* AIcove's Settings: one window, a tab each for Models, Machines, Pictures, Voice, Search and Never write. The pages
 * are the ones slynx's settings have for the same things (pages/models.c, pages/aihelp.c), built
 * with the same form (form.c); this file is their host: the tabs, the page, Apply and Revert, a
 * status line, and the few calls a page expects of it (sys_status, sys_form, sys_spawn …).
 * Leaving a tab with changes not applied drops them, as Revert would. */
#include "slynx.h"
#include "sys.h"
#include "window.h"
#include "tools.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

extern const SysPage page_models, page_machines, page_pictures, page_voice, page_listen, page_search, page_never;

static const SysPage *const TABS[] = { &page_models, &page_machines, &page_pictures, &page_voice, &page_listen, &page_search,
                                       &page_never };
static const char *const IDS[] = { "models", "machines", "pictures", "voice", "listen", "search", "never" };
#define N_TABS ((int) (sizeof TABS / sizeof TABS[0]))

typedef struct {
    SxWindow *win;
    SxScroll *scroll;
    SxWidget *tabs, *title, *about, *status, *apply, *revert, *close;
    SxWidget *stop_all;             /* Stop all, at the right end of the tab row */
    SysForm *form;
    int tab;
} Set;

static Set *S;

/* ---- what a page expects of its host ---- */
SysForm *sys_form(void)
{
    return S ? S->form : NULL;
}

int sys_form_is(SysForm *f, unsigned token)
{
    return f && sys_form() == f && form_token(f) == token;
}

void sys_status(const char *text)
{
    if (S)
        sx_label_set(S->status, text);
}

void sys_spawn(char *const argv[])
{
    sx_spawn(argv, NULL);
}

void sys_go(const char *id)
{
    settings_open(id);
}

const char *sys_page_tab(void)
{
    return "";
}

int sys_page_tab_index(const char *const *names, int n, int dflt)
{
    (void) names; (void) n;
    return dflt;
}

int sys_embedded(void)
{
    return 0;
}

/* AIcove never runs anything as root */
pid_t sys_root(const char *const args[], const char *input, SxRunDone done, void *data)
{
    (void) args; (void) input; (void) done; (void) data;
    return -1;
}

void sys_root_said(int code, const char *out, const char *ok, const char *failed, char *msg, size_t n)
{
    (void) out;
    snprintf(msg, n, "%s", code == 0 ? ok : failed);
}

/* ---- the window ---- */
static void buttons(void *data)
{
    Set *s = data;
    const SysPage *p = TABS[s->tab];
    int has = p->apply != NULL && s->form && form_apply_shown(s->form), dirty = s->form && form_dirty(s->form);
    sx_widget_show(s->apply, has);
    sx_widget_show(s->revert, has);
    sx_widget_disable(s->apply, !dirty);
    sx_widget_disable(s->revert, !dirty);
}

static void open_tab(Set *s, int i)
{
    if (s->form && form_dirty(s->form)) {       /* not applied: not kept */
        char msg[200];
        snprintf(msg, sizeof msg, _("%s: changes not kept."), _(TABS[s->tab]->name));
        sx_label_set(s->status, msg);
    } else {
        sx_label_set(s->status, "");
    }
    if (s->form)
        form_free(s->form);
    s->tab = i;
    const SysPage *p = TABS[i];
    s->form = form_new(s->win, s->scroll, p);
    form_on_change(s->form, buttons, s);
    if (p->build)
        p->build(s->form);
    if (p->load)
        p->load(s->form);
    sx_label_set(s->title, _(p->name));
    sx_label_set(s->about, p->about ? _(p->about) : "");
    sx_tabs_set(s->tabs, i);
    buttons(s);
    sx_scroll_to(s->scroll, 0);
    sx_window_relayout(s->win);
}

static void on_tab(SxWidget *w, void *data)
{
    Set *s = data;
    int i = sx_tabs_get(w);
    if (i >= 0 && i < N_TABS && i != s->tab)
        open_tab(s, i);
}

static void on_apply(SxWidget *w, void *data)
{
    (void) w;
    Set *s = data;
    const SysPage *p = TABS[s->tab];
    char msg[256];
    snprintf(msg, sizeof msg, "%s", _("Applied."));
    if (p->apply && p->apply(s->form, msg, sizeof msg))
        form_clean(s->form);
    sx_label_set(s->status, msg);
    buttons(s);
}

static void on_revert(SxWidget *w, void *data)
{
    (void) w;
    Set *s = data;
    const SysPage *p = TABS[s->tab];
    if (p->load)
        p->load(s->form);
    form_clean(s->form);
    sx_label_set(s->status, _("Back to what the files say."));
    buttons(s);
}

static void on_close_button(SxWidget *w, void *data)
{
    (void) w;
    Set *s = data;
    sx_window_close(s->win);
}

static void paint(SxWindow *w, SxCanvas *c, void *data)
{
    (void) data;
    SxApp *a = w->app;
    int ch = sx_control_height(a), pad = sx_px(a, a->theme.padding);
    int bar = ch + 2 * pad;
    sx_fill(c, &a->theme.bg, 0, 0, w->w, w->h);
    sx_fill(c, &a->theme.border, 0, w->h - bar, w->w, 1);
}

static void layout(SxWindow *w, void *data)
{
    Set *s = data;
    SxApp *a = w->app;
    int pad = sx_px(a, a->theme.padding), ch = sx_control_height(a), bw, bh;
    int bar = ch + 2 * pad, x = 3 * pad, right = w->w - 3 * pad, y = 2 * pad;
    sx_widget_size(s->title, &bw, &bh);
    sx_widget_place(s->title, x, y, right - x, bh);
    y += bh + pad / 2;
    sx_widget_size(s->about, &bw, &bh);
    sx_widget_place(s->about, x, y, right - x, bh);
    y += bh + pad;
    int sw, sh;                     /* Stop all at the right end of the tab row */
    sx_widget_size(s->stop_all, &sw, &sh);
    sx_widget_size(s->tabs, &bw, &bh);
    sx_widget_place(s->tabs, x, y, right - x - sw - 2 * pad, bh);
    sx_widget_place(s->stop_all, right - sw, y + (bh - ch) / 2, sw, ch);
    y += bh + pad;
    SxWidget *header = s->form ? form_get_header(s->form) : NULL;
    if (header) {
        sx_widget_size(header, &bw, &bh);
        sx_widget_place(header, x, y, right - x, bh);
        y += bh + pad;
    }
    sx_scroll_area(s->scroll, 0, y, w->w, w->h - bar - y);
    if (s->form) {
        form_view_height(s->form, w->h - bar - y);
        form_layout(s->form, x, right - x);
    }
    int by = w->h - bar + pad;
    sx_widget_size(s->close, &bw, &bh);
    int bx = w->w - 3 * pad - bw;
    sx_widget_place(s->close, bx, by, bw, ch);
    sx_widget_size(s->apply, &bw, &bh);
    bx -= pad + bw;
    sx_widget_place(s->apply, bx, by, bw, ch);
    sx_widget_size(s->revert, &bw, &bh);
    bx -= pad + bw;
    sx_widget_place(s->revert, bx, by, bw, ch);
    sx_widget_place(s->status, x, by, bx - pad - x, ch);
}

/* Stop all: the model and the helpers marked for it; the tab shown again a moment later, when
 * they've gone (unless it has changes not applied) */
static SysForm *STOPPED_ON;

static void stop_all_shown(SxApp *app, void *data)
{
    (void) app;
    Set *s = data;
    if (S == s && s->form && s->form == STOPPED_ON && !form_dirty(s->form)) {
        const SysPage *p = form_page(s->form);
        if (p->load)
            p->load(s->form);
        sx_window_relayout(s->win);
    }
    STOPPED_ON = NULL;
}

static void on_stop_all(SxWidget *w, void *data)
{
    (void) w;
    Set *s = data;
    char msg[700];
    tools_stop_all(msg, sizeof msg);
    sx_label_set(s->status, msg);
    STOPPED_ON = s->form;
    sx_after(s->win->app, 1500, stop_all_shown, s);
}

static void on_destroy(SxWindow *w, void *data)
{
    (void) w;
    Set *s = data;
    if (s->form)
        form_free(s->form);
    free(s);
    if (S == s)
        S = NULL;
}

void settings_open(const char *id)
{
    int want = 0;
    for (int i = 0; id && i < N_TABS; i++)
        if (!strcasecmp(id, IDS[i]) || (!strncmp(id, "ai/", 3) && !strcasecmp(id + 3, IDS[i])))
            want = i;
    if (S) {                            /* open: to the front, on the tab asked for */
        if (id && want != S->tab)
            open_tab(S, want);
        sx_window_present(S->win);
        return;
    }
    SxApp *app = sys_app();
    Set *s = calloc(1, sizeof *s);
    s->tab = -1;
    int k = sx_px(app, 1000), ww = DisplayWidth(app->dpy, app->screen) * 60 / 100 * 1000 / k,
        wh = DisplayHeight(app->dpy, app->screen) * 70 / 100 * 1000 / k;
    /* TRANSLATORS: the title of AIcove's settings window */
    s->win = sx_window_new_named(app, "settings", _("AIcove settings"), ww > 860 ? ww : 860, wh > 560 ? wh : 560, 760, 480, paint, NULL, s);
    static const char *labels[N_TABS];
    for (int i = 0; i < N_TABS; i++)
        labels[i] = _(TABS[i]->name);
    s->tabs = sx_tabs_new(s->win, labels, N_TABS, want);
    sx_widget_on_change(s->tabs, on_tab, s);
    s->title = sx_label_new(s->win, "", SX_LABEL_HEADING);
    s->about = sx_para_new(s->win, "", SX_LABEL_DIM);
    s->status = sx_label_new(s->win, "", SX_LABEL_DIM);
    s->revert = sx_button_new(s->win, _("Revert"), SX_BUTTON_NORMAL);
    s->apply = sx_button_new(s->win, _("Apply"), SX_BUTTON_ACCENT);
    s->close = sx_button_new(s->win, _("Close"), SX_BUTTON_NORMAL);
    sx_widget_on_change(s->revert, on_revert, s);
    sx_widget_on_change(s->apply, on_apply, s);
    sx_widget_on_change(s->close, on_close_button, s);
    s->stop_all = sx_button_new(s->win, _("Stop all"), SX_BUTTON_NORMAL);
    sx_widget_tip(s->stop_all, _("The model and every helper marked \"Stop all stops it too\" (pictures, voice …)"));
    sx_widget_on_change(s->stop_all, on_stop_all, s);
    s->scroll = sx_scroll_new(s->win);
    s->win->layout = layout;
    s->win->on_destroy = on_destroy;
    S = s;
    open_tab(s, want);
}
