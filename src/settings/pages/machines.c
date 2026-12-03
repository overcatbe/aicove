/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Settings → Machines: the other computers whose models, image servers, voices and web search
 * AIcove can use (../remote.c).
 *
 *   every Host in ~/.ssh/config (and the machines named in ai "machines" that aren't there), one row
 *   each: in AIcove or not, and what it has, or why it didn't answer (ssh's own words, or "neither
 *   AIcove nor slynx is installed there", or what the machine itself says keeps its models from
 *   running: "its models folder … isn't there")
 *   + / − puts it into AIcove or takes it out (ai "machines"); ↻ asks it again
 *   the picked one, under the list: its address, its models and helpers, its problems
 *
 * A machine in AIcove is asked when the tab opens (ssh, in the background, 5 s at most). Its models
 * then show in Models, its helpers in Pictures, Voice and Search, marked with its name. The tab
 * saves by itself: no Apply. */
#define _GNU_SOURCE
#include "../sys.h"
#include "../remote.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXM 64

enum { G_NONE = 1, G_LIST };
enum { A_USE, A_DROP, A_ASK };
static const char *const A_ICON[] = { "list-add", "network-disconnect", "view-refresh" };
static const char *const A_TIP[] = { N_("Use in AIcove"), N_("Don't use in AIcove"), N_("Ask it again") };

static struct {
    SysForm *form;
    unsigned token;
    SshHost h[MAXM];
    int n, picked;
    int used[MAXM], asking[MAXM];
    char text[MAXM][500];
    const char *rows[MAXM];
    int act[MAXM][2];
    SxWidget *head, *list, *details, *check;
} P;

static int here(void)
{
    return sys_form_is(P.form, P.token);
}

/* ---- the machines: ~/.ssh/config's, and the ones named in the setting that it doesn't have ---- */
static void read_machines(void)
{
    P.n = remote_ssh_hosts(P.h, MAXM);
    char hosts[16][64];
    int nm = remote_machines(hosts, 16);
    for (int i = 0; i < nm && P.n < MAXM; i++) {
        int known = 0;
        for (int k = 0; k < P.n && !known; k++)
            known = !strcmp(P.h[k].name, hosts[i]);
        if (!known) {
            memset(&P.h[P.n], 0, sizeof P.h[0]);
            snprintf(P.h[P.n++].name, sizeof P.h[0].name, "%s", hosts[i]);
        }
    }
    for (int k = 0; k < P.n; k++) {
        P.used[k] = 0;
        for (int i = 0; i < nm; i++)
            P.used[k] |= !strcmp(P.h[k].name, hosts[i]);
    }
}

/* what a machine has, in a few words: "14 text models · pictures · voice · search" */
static void summary(const char *host, char *out, size_t n)
{
    static RemoteItem it[REMOTE_MAX];
    int ni = remote_known(it, REMOTE_MAX), models = 0, kinds[4] = { 0 };
    for (int i = 0; i < ni; i++)
        if (!strcmp(it[i].host, host) && it[i].present) {
            models += it[i].kind == RK_MODEL;
            kinds[it[i].kind] = 1;
        }
    *out = 0;
    if (models)
        snprintf(out, n, ngettext("%d text model", "%d text models", (unsigned long) models), models);
    static const char *const K[] = { NULL, N_("pictures"), N_("voice"), N_("search") };
    for (int k = 1; k < 4; k++)
        if (kinds[k])
            snprintf(out + strlen(out), n - strlen(out), "%s%s", *out ? " · " : "", _(K[k]));
    if (!*out)
        snprintf(out, n, "%s", _("nothing set up there"));
}

static void fill(void)
{
    if (!here())
        return;
    int in = 0, ok = 0;
    for (int k = 0; k < P.n; k++) {
        const char *name = P.h[k].name;
        char state[400], has[200], why[300], prob[1][300];
        int answered = remote_available(name);
        if (P.asking[k]) {
            snprintf(state, sizeof state, "%s", _("asking …"));
        } else if (answered) {
            summary(name, has, sizeof has);
            int np = remote_problems(name, prob, 1);
            snprintf(state, sizeof state, "%s%s", has, np ? _(" · ⚠ see below") : "");
        } else if (remote_asked(name) && remote_why(name, why, sizeof why)) {
            snprintf(state, sizeof state, _("no answer: %s"), why);
        } else {
            snprintf(state, sizeof state, "%s", P.used[k] ? _("not asked yet") : "");
        }
        in += P.used[k];
        ok += P.used[k] && answered;
        snprintf(P.text[k], sizeof P.text[0], "%s%s\t%.120s\t%s\t%.300s", P.used[k] && answered ? "● " : "", name,
                 *P.h[k].address ? P.h[k].address : name, P.used[k] ? _("in AIcove") : _("not used"), state);
        P.rows[k] = P.text[k];
    }
    form_show_group(P.form, G_NONE, P.n == 0);
    form_show_group(P.form, G_LIST, P.n > 0);
    char h[200];
    snprintf(h, sizeof h, _("%d in AIcove · %d answered"), in, ok);
    sx_label_set(P.head, h);
    sx_list_set_items(P.list, P.rows, P.n, P.picked < P.n ? P.picked : -1);
    for (int k = 0; k < P.n; k++) {
        P.act[k][0] = P.used[k] ? A_DROP : A_USE;
        P.act[k][1] = A_ASK;
        const char *icons[2] = { A_ICON[P.act[k][0]], A_ICON[A_ASK] },
                   *tips[2] = { _(A_TIP[P.act[k][0]]), _(A_TIP[A_ASK]) };
        sx_list_row_actions(P.list, k, icons, tips, 2);
    }
    /* the picked one, in full */
    char d[3000] = "";
    if (P.picked >= 0 && P.picked < P.n) {
        const SshHost *x = &P.h[P.picked];
        size_t l = 0;
        l += (size_t) snprintf(d + l, sizeof d - l, "%s", x->name);
        if (*x->address || *x->user)
            l += (size_t) snprintf(d + l, sizeof d - l, "   (%s%s%s)", x->user, *x->user ? "@" : "",
                                   *x->address ? x->address : x->name);
        char why[300], prob[6][300];
        if (remote_available(x->name)) {
            static RemoteItem it[REMOTE_MAX];
            int ni = remote_known(it, REMOTE_MAX);
            static const char *const K[] = { N_("Text models"), N_("Pictures"), N_("Voice"), N_("Search") };
            for (int k = 0; k < 4 && l < sizeof d; k++) {
                int first = 1;
                for (int i = 0; i < ni && l < sizeof d; i++) {
                    if (strcmp(it[i].host, x->name) || it[i].kind != k)
                        continue;
                    l += (size_t) snprintf(d + l, sizeof d - l, "%s%s%s%s", first ? "\n" : ", ",
                                           first ? _(K[k]) : "", first ? ": " : "", it[i].name);
                    if (!it[i].present && l < sizeof d)
                        l += (size_t) snprintf(d + l, sizeof d - l, "%s", _(" (missing there)"));
                    first = 0;
                }
            }
            int np = remote_problems(x->name, prob, 6);
            for (int i = 0; i < np && l < sizeof d; i++)
                l += (size_t) snprintf(d + l, sizeof d - l, "\n⚠ %s", prob[i]);
            if (!P.used[P.picked] && l < sizeof d)
                snprintf(d + l, sizeof d - l, "\n%s", _("Not in AIcove: + puts it in."));
        } else if (remote_asked(x->name) && remote_why(x->name, why, sizeof why)) {
            snprintf(d + l, sizeof d - l, "\n%s %s", _("It didn't answer:"), why);
        } else if (!P.used[P.picked]) {
            snprintf(d + l, sizeof d - l, "\n%s", _("Not in AIcove: + puts it in and asks it what it has."));
        }
    }
    sx_para_set(P.details, d);
    sx_window_relayout(form_window(P.form));
}

/* ---- asking, in the background ---- */
static void answered(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    char *host = data;
    remote_store(host, code, out);
    if (here())
        for (int k = 0; k < P.n; k++)
            if (!strcmp(P.h[k].name, host))
                P.asking[k] = 0;
    free(host);
    fill();
}

static void ask(int k)
{
    if (P.asking[k])
        return;
    char *argv[8], buf[300], *host = strdup(P.h[k].name);
    remote_ask_argv(P.h[k].name, argv, buf, sizeof buf);
    if (host && sx_run_async(sys_app(), argv, NULL, NULL, SX_RUN_STDERR, answered, host) >= 0)
        P.asking[k] = 1;
    else
        free(host);
}

static void on_action(SxWidget *w, int row, int act, void *data)
{
    (void) w; (void) data;
    if (row < 0 || row >= P.n || act < 0 || act > 1)
        return;
    P.picked = row;
    char msg[300] = "";
    switch (P.act[row][act]) {
    case A_USE:
        if (remote_use(sys_app(), P.h[row].name, 1)) {
            P.used[row] = 1;
            snprintf(msg, sizeof msg, _("%s is in AIcove now."), P.h[row].name);
            ask(row);
        } else {
            snprintf(msg, sizeof msg, "%s", _("The settings couldn't be saved."));
        }
        break;
    case A_DROP:
        if (remote_use(sys_app(), P.h[row].name, 0)) {
            P.used[row] = 0;
            snprintf(msg, sizeof msg, _("AIcove doesn't use %s any more."), P.h[row].name);
        }
        break;
    case A_ASK:
        ask(row);
        break;
    }
    if (*msg)
        sys_status(msg);
    fill();
}

static void on_pick(SxWidget *w, void *d)
{
    (void) d;
    P.picked = sx_list_get(w);
    fill();
}

static void on_check(SxWidget *w, void *d)
{
    (void) w; (void) d;
    for (int k = 0; k < P.n; k++)
        if (P.used[k])
            ask(k);
    fill();
}

static void build(SysForm *f)
{
    SxWindow *win = form_window(f);
    memset(&P, 0, sizeof P);
    P.form = f;
    P.token = form_token(f);
    P.picked = -1;
    form_full_width(f);
    form_show_apply(f, 0);
    form_text(f, _("Other computers whose models, image servers, voices and web search AIcove can use, e.g. a "
                   "GPU box. They come from your ssh settings (~/.ssh/config). AIcove reaches them with ssh and "
                   "a key (never a password), starts things there and brings them here through an ssh tunnel, "
                   "so nothing goes over the network unencrypted. The other machine needs AIcove or slynx."));
    form_group(f, G_NONE);
    form_heading(f, N_("such empty"));
    form_text(f, _("No machines in ~/.ssh/config yet."));
    form_group(f, G_LIST);
    P.head = sx_label_new(win, "", SX_LABEL_HEADING);
    P.check = sx_button_new(win, _("Ask them all again"), SX_BUTTON_NORMAL);
    sx_widget_on_change(P.check, on_check, NULL);
    SxWidget *top[] = { P.check };
    form_item(f, P.head, top, 1);
    P.list = sx_list_new(win, NULL, 0, -1);
    sx_widget_on_change(P.list, on_pick, NULL);
    sx_list_on_action(P.list, on_action, NULL);
    form_fill(f, P.list, 160, 140);
    P.details = sx_para_new(win, "", SX_LABEL_NORMAL);
    form_wide(f, P.details);
    form_group(f, 0);
}

static void load(SysForm *f)
{
    (void) f;
    read_machines();
    for (int k = 0; k < P.n; k++)
        if (P.used[k])
            ask(k);
    for (int k = 0; k < P.n && P.picked < 0; k++)
        if (P.used[k])
            P.picked = k;
    fill();
}

const SysPage page_machines = {
    .area = N_("AI"),
    /* TRANSLATORS: Settings → Machines: other computers AIcove uses */
    .name = N_("Machines"),
    .id = "machines",
    .words = "machines computers ssh remote gpu box server network other",
    .about = N_("Other computers AIcove can use: their models, pictures, voices and search."),
    .build = build,
    .load = load,
};
