/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The jobs' window: one for every persona's jobs (the agent in the top bar), one for a persona's
 * (its clock, with + New job).
 *
 *   left    the jobs: when each runs next; per row Run now, Pause / Go on, ✎ (its settings)
 *   right   the job clicked, two tabs:
 *             Runs       what it found, newest first (its chats); a click opens one in the chat window
 *             Settings   its name, when, task, tools, model, paused; Save, Revert
 *
 * Right-click on a job: Settings…, Delete (into the trash). Saving or pausing writes the crontab
 * again (jobs.c). Another job, + New job or closing with changes not saved asks first. The list
 * reads the jobs again every few seconds while it's open, so a run that finished shows. */
#define _GNU_SOURCE
#include "jobwin.h"
#include "jobs.h"
#include "history.h"
#include "../settings/sys.h"
#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/stat.h>

/* ---- one row: a job and its persona ---- */
typedef struct {
    char pid[128], pname[128], pdir[1024];
    Job j;                          /* task and other freed: the list needs only the head and state */
    char line[600];
} Row;

enum { G_TIME = 1, G_DAY, G_EVERY, G_DATE };
static const int EVERY[] = { 5, 10, 15, 20, 30, 60, 120, 180, 240, 360, 720 };
#define N_EVERY ((int) (sizeof EVERY / sizeof EVERY[0]))
enum { TAB_RUNS, TAB_SETTINGS };
enum { PEND_NONE, PEND_ROW, PEND_NEW, PEND_CLOSE };

typedef struct {
    int all;                        /* every persona's (1) or one's (0) */
    char pid[128];                  /* one: whose */
    SxApp *app;
    SxWindow *win;
    SxWidget *list, *add, *status, *empty;
    Row *r;
    int n;
    const char **lines;
    int timer, menu_row;
    void (*result)(const char *id, const char *file);
    /* the right side: the job shown (sel), its tabs */
    char sel_pid[128], sel_jid[96];
    int is_new;                     /* a new job, not saved yet (its persona: pid) */
    int tab;
    SxWidget *tabs, *head;
    /* its runs */
    SxWidget *runs, *runs_none;
    char run_files[200][CHAT_FILE], run_lines[200][300];
    int nruns;
    time_t runs_seen;
    char runs_for[300];
    /* its settings: a form in a scroll region of this window */
    SxScroll *scroll;
    SysForm *f;
    SysPage page;
    Persona ep;
    Job ej;                         /* as saved (id "" for a new one) */
    SxWidget *name, *when, *day, *time, *every, *date, *task, *paused, *tool[3], *model, *save, *revert;
    char mids[64][64], mnames[64][128];
    int n_models, loading;
    /* what waits for "Not saved": the job to show next, a new one, closing */
    int pend;
    char pend_pid[128], pend_jid[96];
} List;

static List ALL, ONE;

static void persona_of(const Row *r, Persona *p)
{
    memset(p, 0, sizeof *p);
    snprintf(p->id, sizeof p->id, "%s", r->pid);
    snprintf(p->name, sizeof p->name, "%s", r->pname);
    snprintf(p->dir, sizeof p->dir, "%s", r->pdir);
}

/* "today 07:00", "tomorrow 07:00", "Tue 3 Dec 07:00" */
static void when_next(time_t at, char *out, size_t n)
{
    time_t now = time(NULL);
    struct tm a, t;
    localtime_r(&at, &a);
    localtime_r(&now, &t);
    char hm[16];
    strftime(hm, sizeof hm, "%H:%M", &a);
    struct tm tomorrow = t;
    tomorrow.tm_mday++;
    tomorrow.tm_isdst = -1;
    time_t tm_ = mktime(&tomorrow);
    localtime_r(&tm_, &tomorrow);
    if (a.tm_year == t.tm_year && a.tm_yday == t.tm_yday)
        snprintf(out, n, _("today %s"), hm);
    else if (a.tm_year == tomorrow.tm_year && a.tm_yday == tomorrow.tm_yday)
        snprintf(out, n, _("tomorrow %s"), hm);
    else
        strftime(out, n, "%a %d %b %H:%M", &a);
}

static void add_rows(List *l, const Persona *p)
{
    Job *js;
    int nj = jobs_load(p, &js);
    for (int k = 0; k < nj; k++) {
        Row *t = realloc(l->r, sizeof *t * (size_t) (l->n + 1));
        if (!t)
            break;
        l->r = t;
        Row *r = &l->r[l->n++];
        memset(r, 0, sizeof *r);
        snprintf(r->pid, sizeof r->pid, "%s", p->id);
        snprintf(r->pname, sizeof r->pname, "%s", p->name);
        snprintf(r->pdir, sizeof r->pdir, "%s", p->dir);
        r->j = js[k];
        free(r->j.task);
        free(r->j.other);
        r->j.task = r->j.other = NULL;
        char when[100], next[100] = "";
        job_when_text(&r->j, when, sizeof when);
        time_t at = job_next(&r->j, time(NULL));
        if (r->j.paused)
            snprintf(next, sizeof next, "%s", _("paused"));
        else if (at)
            when_next(at, next, sizeof next);
        const char *err = *r->j.last_error ? "  ⚠" : "";
        if (l->all)
            snprintf(r->line, sizeof r->line, "%s · %s   %s%s", p->name, r->j.name, *next ? next : when, err);
        else
            snprintf(r->line, sizeof r->line, "%s   %s · %s%s", r->j.name, when, *next ? next : "—", err);
    }
    free(js);                       /* the jobs' strings were freed or moved above */
}

static int row_of(List *l, const char *pid, const char *jid)
{
    for (int i = 0; i < l->n; i++)
        if (!strcmp(l->r[i].pid, pid) && !strcmp(l->r[i].j.id, jid))
            return i;
    return -1;
}

static void say(List *l, const char *text)
{
    sx_label_set(l->status, text);
}

/* ---- the runs of the job shown: read again when its persona's chats changed (or another job) ---- */
static void fill_runs(List *l, int again)
{
    if (!l->runs)
        return;
    int row = l->is_new ? -1 : row_of(l, l->sel_pid, l->sel_jid);
    char key[300] = "";
    time_t seen = 0;
    if (row >= 0) {
        snprintf(key, sizeof key, "%s/%s", l->sel_pid, l->sel_jid);
        char dir[1200];
        struct stat st;
        snprintf(dir, sizeof dir, "%s/chats", l->r[row].pdir);
        if (!stat(dir, &st))
            seen = st.st_mtime;
    }
    if (!again && !strcmp(key, l->runs_for) && seen == l->runs_seen)
        return;
    snprintf(l->runs_for, sizeof l->runs_for, "%s", key);
    l->runs_seen = seen;
    l->nruns = 0;
    if (row >= 0) {
        Persona p;
        persona_of(&l->r[row], &p);
        Job j;
        if (job_load(&p, l->sel_jid, &j)) {
            l->nruns = history_runs(&p, j.name, j.task, l->run_files, l->run_lines, 200);
            job_free(&j);
        }
    }
    const char *items[200];
    for (int i = 0; i < l->nruns; i++)
        items[i] = l->run_lines[i];
    sx_list_set_items(l->runs, items, l->nruns, -1);
    sx_label_set(l->runs_none, l->is_new ? _("A new job: no runs yet.")
                               : row < 0 ? _("Click a job: what it found shows here.") : _("No runs yet."));
    sx_widget_show(l->runs_none, l->tab == TAB_RUNS && l->nruns == 0);
}

/* ---- its settings ---- */
static void edit_touched(SxWidget *w, void *data)
{
    (void) w;
    List *l = data;
    if (l->loading)
        return;
    form_changed(l->f);
    sx_widget_disable(l->save, 0);
    sx_widget_disable(l->revert, 0);
}

static void show_when(List *l)
{
    int k = sx_dropdown_get(l->when);
    form_show_group(l->f, G_TIME, k == WHEN_DAILY || k == WHEN_WEEKLY || k == WHEN_ONCE);
    form_show_group(l->f, G_DAY, k == WHEN_WEEKLY);
    form_show_group(l->f, G_EVERY, k == WHEN_EVERY);
    form_show_group(l->f, G_DATE, k == WHEN_ONCE);
    sx_window_relayout(l->win);
}

static void when_changed(SxWidget *w, void *data)
{
    List *l = data;
    show_when(l);
    edit_touched(w, l);
}

static void edit_fill(List *l)
{
    l->loading = 1;
    Job *j = &l->ej;
    sx_entry_set(l->name, j->name);
    sx_dropdown_set(l->when, j->when);
    sx_dropdown_set(l->day, j->weekday % 7);
    char t[16];
    snprintf(t, sizeof t, "%02d:%02d", j->hour, j->minute);
    sx_entry_set(l->time, t);
    int ev = 4;
    for (int i = 0; i < N_EVERY; i++)
        if (EVERY[i] == j->every)
            ev = i;
    sx_dropdown_set(l->every, ev);
    char d[32] = "";
    if (j->year)
        snprintf(d, sizeof d, "%04d-%02d-%02d", j->year, j->month, j->day);
    else {
        time_t tomorrow = time(NULL) + 86400;
        struct tm tm;
        localtime_r(&tomorrow, &tm);
        strftime(d, sizeof d, "%Y-%m-%d", &tm);
    }
    sx_entry_set(l->date, d);
    sx_textbox_set(l->task, j->task ? j->task : "");
    sx_check_set(l->paused, j->paused);
    for (int k = 0; k < 3; k++)
        sx_check_set(l->tool[k], j->tools & (1 << k));
    int m = 0;
    for (int i = 0; i < l->n_models; i++)
        if (!strcasecmp(l->mids[i], j->model))
            m = i + 1;
    sx_dropdown_set(l->model, m);
    show_when(l);
    l->loading = 0;
    form_clean(l->f);
    sx_widget_disable(l->save, 1);
    sx_widget_disable(l->revert, 1);
}

static void blank_job(Job *j)
{
    memset(j, 0, sizeof *j);
    j->hour = 7;
    j->every = 30;
    j->task = strdup("");
    j->other = strdup("");
}

/* the job to show on the right: pid/jid (jid "": a new one of persona pid) */
static void show_job(List *l, const char *pid, const char *jid)
{
    char p_[128], j_[96];               /* they may point into what changes below */
    snprintf(p_, sizeof p_, "%s", pid);
    snprintf(j_, sizeof j_, "%s", jid);
    snprintf(l->sel_pid, sizeof l->sel_pid, "%s", p_);
    snprintf(l->sel_jid, sizeof l->sel_jid, "%s", j_);
    l->is_new = !*j_;
    job_free(&l->ej);
    int row = l->is_new ? -1 : row_of(l, p_, j_);
    memset(&l->ep, 0, sizeof l->ep);
    if (row >= 0) {
        persona_of(&l->r[row], &l->ep);
    } else if (*p_) {
        Persona p;
        if (persona_load(p_, &p)) {
            snprintf(l->ep.id, sizeof l->ep.id, "%s", p.id);
            snprintf(l->ep.name, sizeof l->ep.name, "%s", p.name);
            snprintf(l->ep.dir, sizeof l->ep.dir, "%s", p.dir);
            persona_free(&p);
        }
    }
    if (l->is_new || !job_load(&l->ep, j_, &l->ej))
        blank_job(&l->ej);
    char head[300];
    if (l->is_new)
        snprintf(head, sizeof head, _("A new job for %s"), l->ep.name);
    else if (l->all)
        snprintf(head, sizeof head, "%s · %s", l->ep.name, l->ej.name);
    else
        snprintf(head, sizeof head, "%s", l->ej.name);
    sx_label_set(l->head, *l->ep.id ? head : "");
    edit_fill(l);
    sx_list_set(l->list, row);
    fill_runs(l, 1);
    sx_window_relayout(l->win);
}

static void set_tab(List *l, int tab)
{
    l->tab = tab;
    sx_tabs_set(l->tabs, tab);
    form_show_tab(l->f, tab == TAB_SETTINGS ? 1 : 2);     /* 2: none of its rows */
    sx_widget_show(l->runs, tab == TAB_RUNS);
    sx_widget_show(l->runs_none, tab == TAB_RUNS && l->nruns == 0);
    sx_widget_show(l->save, tab == TAB_SETTINGS);
    sx_widget_show(l->revert, tab == TAB_SETTINGS);
    sx_window_relayout(l->win);
}

static void refill_both(void);

static int edit_save(List *l)
{
    if (!*l->ep.id)
        return 0;
    Job j = l->ej;
    char name[128];
    snprintf(name, sizeof name, "%s", sx_entry_get(l->name));
    sx_trim(name);
    if (!*name) {
        say(l, _("It needs a name."));
        return 0;
    }
    snprintf(j.name, sizeof j.name, "%s", name);
    j.when = sx_dropdown_get(l->when);
    j.weekday = sx_dropdown_get(l->day);
    j.every = EVERY[sx_dropdown_get(l->every) >= 0 ? sx_dropdown_get(l->every) : 4];
    int h = -1, m = -1, Y = 0, M = 0, D = 0;
    if (sscanf(sx_entry_get(l->time), "%d:%d", &h, &m) != 2 || h < 0 || h > 23 || m < 0 || m > 59) {
        say(l, _("The time: like 07:30."));
        return 0;
    }
    j.hour = h;
    j.minute = m;
    if (j.when == WHEN_ONCE) {
        if (sscanf(sx_entry_get(l->date), "%d-%d-%d", &Y, &M, &D) != 3 || M < 1 || M > 12 || D < 1 || D > 31) {
            say(l, _("The day: like 2026-12-24."));
            return 0;
        }
        j.year = Y;
        j.month = M;
        j.day = D;
    }
    char *task = strdup(sx_textbox_get(l->task));
    if (!task)
        return 0;
    sx_trim(task);
    if (!*task) {
        free(task);
        say(l, _("Write what it should do."));
        return 0;
    }
    j.task = task;
    j.paused = sx_check_get(l->paused);
    j.tools = 0;
    for (int k = 0; k < 3; k++)
        if (sx_check_get(l->tool[k]))
            j.tools |= 1 << k;
    int mi = sx_dropdown_get(l->model);
    snprintf(j.model, sizeof j.model, "%s", mi > 0 && mi <= l->n_models ? l->mids[mi - 1] : "");
    int err = job_save(&l->ep, &j);
    free(task);
    if (err) {
        char msg[300];
        snprintf(msg, sizeof msg, _("Couldn't save: %s"), strerror(err));
        say(l, msg);
        return 0;
    }
    char msg[200], pid[128], jid[96];
    jobs_cron_sync(msg, sizeof msg);
    snprintf(pid, sizeof pid, "%s", l->ep.id);
    snprintf(jid, sizeof jid, "%s", j.id);          /* a new one has its id now */
    refill_both();
    form_clean(l->f);
    show_job(l, pid, jid);
    say(l, msg);
    return 1;
}

static void save_clicked(SxWidget *w, void *data)
{
    (void) w;
    edit_save(data);
}

static void revert_clicked(SxWidget *w, void *data)
{
    (void) w;
    edit_fill(data);
}

/* ---- changes not saved: asked before another job, a new one or closing ---- */
static void do_pending(List *l)
{
    int what = l->pend;
    l->pend = PEND_NONE;
    if (what == PEND_ROW) {
        show_job(l, l->pend_pid, l->pend_jid);
    } else if (what == PEND_NEW) {
        show_job(l, l->pid, "");
        set_tab(l, TAB_SETTINGS);
    } else if (what == PEND_CLOSE) {
        form_clean(l->f);
        sx_window_close(l->win);
    }
}

static void pending_answer(int button, void *data)
{
    List *l = data;
    if (button == 1 || (button == 2 && edit_save(l))) {
        form_clean(l->f);
        do_pending(l);
    } else {                            /* keep editing: the list shows the job edited */
        l->pend = PEND_NONE;
        sx_list_set(l->list, l->is_new ? -1 : row_of(l, l->sel_pid, l->sel_jid));
    }
}

static void when_saved(List *l, int what, const char *pid, const char *jid)
{
    l->pend = what;
    snprintf(l->pend_pid, sizeof l->pend_pid, "%s", pid ? pid : "");
    snprintf(l->pend_jid, sizeof l->pend_jid, "%s", jid ? jid : "");
    if (!form_dirty(l->f)) {
        do_pending(l);
        return;
    }
    set_tab(l, TAB_SETTINGS);
    const char *b[3] = { _("Keep editing"), _("Don't save"), _("Save") };
    sx_ask(l->app, l->win, _("Not saved"), _("This job isn't saved."), b, 3, pending_answer, l);
}

/* ---- the list ---- */
static void fill(List *l)
{
    free(l->r);
    free(l->lines);
    l->r = NULL;
    l->lines = NULL;
    l->n = 0;
    if (l->all) {
        Persona *ps;
        int np = personas_load(&ps);
        for (int i = 0; i < np; i++)
            add_rows(l, &ps[i]);
        personas_free(ps, np);
    } else {
        Persona p;
        if (persona_load(l->pid, &p)) {
            add_rows(l, &p);
            persona_free(&p);
        }
    }
    l->lines = calloc((size_t) (l->n ? l->n : 1), sizeof *l->lines);
    for (int i = 0; i < l->n && l->lines; i++)
        l->lines[i] = l->r[i].line;
    sx_list_set_items(l->list, l->lines, l->n, -1);
    static const char *const RUN = "media-playback-start", *const PAUSE = "media-playback-stop",
                             *const EDIT = "document-edit";
    for (int i = 0; i < l->n; i++) {
        const char *icons[3] = { RUN, PAUSE, EDIT };
        const char *tips[3] = { _("Run now"), l->r[i].j.paused ? _("Go on") : _("Pause"), _("Settings") };
        sx_list_row_actions(l->list, i, icons, tips, 3);
    }
    sx_widget_show(l->empty, l->n == 0);
    if (!l->is_new)
        sx_list_set(l->list, row_of(l, l->sel_pid, l->sel_jid));
    fill_runs(l, 0);
}

static void refill_both(void)
{
    if (ALL.win)
        fill(&ALL);
    if (ONE.win)
        fill(&ONE);
}

static void self_path(char *out, size_t n)
{
    ssize_t l = readlink("/proc/self/exe", out, n - 1);
    if (l <= 0)
        snprintf(out, n, "aicove");
    else
        out[l] = 0;
}

static void row_action(SxWidget *w, int row, int action, void *data)
{
    (void) w;
    List *l = data;
    if (row < 0 || row >= l->n)
        return;
    Row *r = &l->r[row];
    Persona p;
    persona_of(r, &p);
    if (action == 0) {              /* run now: on its own, like cron would */
        char exe[1024], pj[300];
        self_path(exe, sizeof exe);
        snprintf(pj, sizeof pj, "%s/%s", r->pid, r->j.id);
        char *argv[] = { exe, "--job", pj, NULL };
        sx_spawn(argv, NULL);
        char t[300];
        snprintf(t, sizeof t, _("%s runs"), r->j.name);
        say(l, t);
    } else if (action == 1) {       /* pause / go on */
        Job j;
        if (job_load(&p, r->j.id, &j)) {
            j.paused = !j.paused;
            job_save(&p, &j);
            job_free(&j);
            char msg[200], pid[128], jid[96];
            jobs_cron_sync(msg, sizeof msg);
            int shown = !l->is_new && !strcmp(r->pid, l->sel_pid) && !strcmp(r->j.id, l->sel_jid);
            snprintf(pid, sizeof pid, "%s", l->sel_pid);
            snprintf(jid, sizeof jid, "%s", l->sel_jid);
            refill_both();
            if (shown && !form_dirty(l->f))         /* its Paused box, as it is now */
                show_job(l, pid, jid);
            say(l, msg);
        }
    } else if (action == 2) {       /* its settings */
        if (l->is_new || strcmp(r->pid, l->sel_pid) || strcmp(r->j.id, l->sel_jid))
            when_saved(l, PEND_ROW, r->pid, r->j.id);
        set_tab(l, TAB_SETTINGS);
    }
}

/* a job clicked: it on the right */
static void picked(SxWidget *w, void *data)
{
    List *l = data;
    int i = sx_list_get(w);
    if (i < 0 || i >= l->n)
        return;
    if (!l->is_new && !strcmp(l->r[i].pid, l->sel_pid) && !strcmp(l->r[i].j.id, l->sel_jid))
        return;
    when_saved(l, PEND_ROW, l->r[i].pid, l->r[i].j.id);
}

/* a run clicked: that chat in the chat window */
static void run_picked(SxWidget *w, void *data)
{
    List *l = data;
    int i = sx_list_get(w);
    if (i < 0 || i >= l->nruns || !l->result)
        return;
    l->result(l->sel_pid, l->run_files[i]);
    sx_list_set(w, -1);
}

static void tab_changed(SxWidget *w, void *data)
{
    set_tab(data, sx_tabs_get(w));
}

static void menu_settings(SxMenu *m, int item, void *data)
{
    (void) m;
    (void) item;
    List *l = data;
    if (l->menu_row >= 0 && l->menu_row < l->n)
        row_action(l->list, l->menu_row, 2, l);
}

static void menu_delete(SxMenu *m, int item, void *data)
{
    (void) m;
    (void) item;
    List *l = data;
    if (l->menu_row < 0 || l->menu_row >= l->n)
        return;
    Row *r = &l->r[l->menu_row];
    Persona p;
    persona_of(r, &p);
    int shown = !l->is_new && !strcmp(r->pid, l->sel_pid) && !strcmp(r->j.id, l->sel_jid);
    job_trash(&p, &r->j);
    char msg[200];
    jobs_cron_sync(msg, sizeof msg);
    refill_both();
    if (shown) {                        /* it's gone: the first one, if any */
        form_clean(l->f);
        if (l->n)
            show_job(l, l->r[0].pid, l->r[0].j.id);
        else
            show_job(l, l->all ? "" : l->pid, "");
    }
    say(l, msg);
}

static void menu_done(SxMenu *m, void *data)
{
    (void) data;
    sx_menu_free(m);
}

static void list_menu(SxWidget *w, int row, void *data)
{
    (void) w;
    List *l = data;
    if (row < 0 || row >= l->n)
        return;
    l->menu_row = row;
    SxMenu *m = sx_menu_new(l->app);
    sx_menu_add(m, _("Settings…"), menu_settings, l);
    sx_menu_add(m, _("Delete"), menu_delete, l);
    sx_menu_on_done(m, menu_done, NULL);
    sx_menu_popup_at_pointer(m, 1);
}

static void add_clicked(SxWidget *w, void *data)
{
    (void) w;
    when_saved(data, PEND_NEW, NULL, NULL);
}

static void tick(SxApp *app, void *data)
{
    List *l = data;
    l->timer = 0;
    if (!l->win)
        return;
    fill(l);
    l->timer = sx_after(app, 5000, tick, l);
}

static int on_key(SxWindow *w, KeySym ks, unsigned state, void *data)
{
    (void) w;
    List *l = data;
    if (ks == XK_Escape) {
        when_saved(l, PEND_CLOSE, NULL, NULL);
        return 1;
    }
    if ((state & ControlMask) && (ks == XK_s || ks == XK_S)) {
        edit_save(l);
        return 1;
    }
    return 0;
}

static void on_close(SxWindow *w, void *data)
{
    (void) w;
    when_saved(data, PEND_CLOSE, NULL, NULL);
}

static void layout(SxWindow *w, void *data)
{
    List *l = data;
    if (!l->status || !l->f)
        return;
    SxApp *a = w->app;
    int p = sx_px(a, a->theme.padding > 0 ? a->theme.padding : 8), ch = sx_control_height(a), bw = 0, bh, ew, eh;
    int bottom = w->h - p - ch, right = w->w - p;
    int lw = (w->w - 3 * p) * 40 / 100, rx = 2 * p + lw, rw = w->w - p - rx;
    /* the bottom row: + New job, the status; Save and Revert on the right (Settings) */
    if (l->add) {
        sx_widget_size(l->add, &bw, &bh);
        sx_widget_place(l->add, p, bottom, bw, ch);
    }
    int sx = l->add ? p + bw + p : p;
    sx_widget_size(l->save, &bw, &bh);
    sx_widget_place(l->save, right - bw, bottom, bw, ch);
    right -= bw + p;
    sx_widget_size(l->revert, &bw, &bh);
    sx_widget_place(l->revert, right - bw, bottom, bw, ch);
    right -= bw + p;
    sx_widget_place(l->status, sx, bottom, (l->tab == TAB_SETTINGS ? right : w->w - p) - sx, ch);
    /* left: the jobs */
    sx_widget_place(l->list, p, p, lw, bottom - 2 * p);
    sx_widget_size(l->empty, &ew, &eh);
    sx_widget_place(l->empty, p, p, lw, eh);
    /* right: the job's name, its tabs, then Runs or Settings */
    int hh = sx_font_height(a->font_bold) + p, y = p;
    sx_widget_place(l->head, rx, y, rw, hh);
    y += hh;
    sx_widget_size(l->tabs, &bw, &bh);
    sx_widget_place(l->tabs, rx, y, rw, bh);
    y += bh + p;
    int body = bottom - p - y;
    sx_widget_place(l->runs, rx, y, rw, body);
    sx_widget_size(l->runs_none, &ew, &eh);
    sx_widget_place(l->runs_none, rx, y, rw, eh);
    /* laid out on Runs too: that's where its rows (on its tab) are hidden */
    sx_scroll_area(l->scroll, rx, y, l->tab == TAB_SETTINGS ? rw : 0, l->tab == TAB_SETTINGS ? body : 0);
    form_grow_height(l->f, body);
    form_layout(l->f, rx, rw - sx_px(a, 12));       /* its scroll bar beside it */
}

static void paint(SxWindow *w, SxCanvas *c, void *data)
{
    (void) data;
    sx_fill(c, &w->app->theme.bg, 0, 0, w->w, w->h);
}

static void destroyed(SxWindow *w, void *data)
{
    (void) w;
    List *l = data;
    if (l->timer)
        sx_after_cancel(l->app, l->timer);
    if (l->f)
        form_free(l->f);
    job_free(&l->ej);
    free(l->r);
    free(l->lines);
    memset(l, 0, sizeof *l);
}

/* the settings' form, in the window's scroll region (its rows on tab 1: hidden on Runs) */
static void build_form(List *l)
{
    SxWindow *win = l->win;
    l->scroll = sx_scroll_new(win);
    l->page = (SysPage) { .name = "", .about = "" };
    l->f = form_new(win, l->scroll, &l->page);
    SysForm *f = l->f;
    form_full_width(f);
    form_tab(f, 1);
    l->name = sx_entry_new(win, "", _("its name"));
    sx_entry_live(l->name, 1);
    sx_widget_on_change(l->name, edit_touched, l);
    form_row(f, _("Name"), l->name);
    const char *kinds[N_WHEN] = { _("Daily"), _("Weekly"), _("Hourly"), _("Every …"), _("Once") };
    l->when = sx_dropdown_new(win, kinds, N_WHEN, 0);
    sx_widget_on_change(l->when, when_changed, l);
    form_row(f, _("When"), l->when);
    form_group(f, G_DAY);
    const char *days[7] = { _("Sunday"), _("Monday"), _("Tuesday"), _("Wednesday"), _("Thursday"), _("Friday"),
                            _("Saturday") };
    l->day = sx_dropdown_new(win, days, 7, 1);
    sx_widget_on_change(l->day, edit_touched, l);
    form_row(f, _("Day"), l->day);
    form_group(f, G_DATE);
    l->date = sx_entry_new(win, "", "2026-12-24");
    sx_entry_live(l->date, 1);
    sx_entry_chars(l->date, 12);
    sx_widget_on_change(l->date, edit_touched, l);
    form_row(f, _("Date"), l->date);
    form_group(f, G_TIME);
    l->time = sx_entry_new(win, "", "07:30");
    sx_entry_live(l->time, 1);
    sx_entry_chars(l->time, 6);
    sx_widget_on_change(l->time, edit_touched, l);
    form_row(f, _("Time"), l->time);
    form_group(f, G_EVERY);
    char ev_names[N_EVERY][32];
    const char *evs[N_EVERY];
    for (int i = 0; i < N_EVERY; i++) {
        if (EVERY[i] < 60)
            snprintf(ev_names[i], sizeof ev_names[i], _("%d minutes"), EVERY[i]);
        else
            snprintf(ev_names[i], sizeof ev_names[i], _("%d h"), EVERY[i] / 60);
        evs[i] = ev_names[i];
    }
    l->every = sx_dropdown_new(win, evs, N_EVERY, 4);
    sx_widget_on_change(l->every, edit_touched, l);
    form_row(f, _("Every"), l->every);
    form_group(f, 0);
    const char *tnames[3] = { _("Web"), _("Pictures"), _("Voice") };
    for (int k = 0; k < 3; k++) {
        l->tool[k] = sx_check_new(win, tnames[k], 0);
        sx_widget_on_change(l->tool[k], edit_touched, l);
    }
    form_line(f, _("Tools"), l->tool, 3);
    l->n_models = slynx_models(l->mids, l->mnames, 64);
    const char *mitems[65];
    mitems[0] = _("The persona's model");
    for (int i = 0; i < l->n_models; i++)
        mitems[i + 1] = l->mnames[i];
    l->model = sx_dropdown_new(win, mitems, l->n_models + 1, 0);
    sx_widget_on_change(l->model, edit_touched, l);
    form_row(f, _("Model"), l->model);
    form_text(f, N_("Started when none runs. One that runs already is used as it is, never stopped for a job."));
    l->paused = sx_check_new(win, _("Paused"), 0);
    sx_widget_on_change(l->paused, edit_touched, l);
    form_wide(f, l->paused);
    form_heading(f, N_("Task"));
    l->task = sx_textbox_new(win, "", 10);
    sx_textbox_wrap(l->task, 1);
    sx_widget_on_change(l->task, edit_touched, l);
    form_grow(f, l->task, 160);
    l->save = sx_button_new(win, _("Save"), SX_BUTTON_ACCENT);
    sx_widget_on_change(l->save, save_clicked, l);
    l->revert = sx_button_new(win, _("Revert"), SX_BUTTON_NORMAL);
    sx_widget_on_change(l->revert, revert_clicked, l);
}

static void open_list(List *l, SxApp *app, int all, const Persona *p, void (*result)(const char *, const char *))
{
    if (l->win && (all || !strcmp(l->pid, p->id))) {
        fill(l);
        sx_window_present(l->win);
        return;
    }
    if (l->win) {                   /* another persona's: this one instead */
        form_clean(l->f);
        sx_window_close(l->win);
    }
    memset(l, 0, sizeof *l);
    l->all = all;
    l->app = app;
    l->result = result;
    if (p)
        snprintf(l->pid, sizeof l->pid, "%s", p->id);
    char title[300];
    if (all)
        snprintf(title, sizeof title, "%s", _("Jobs"));
    else
        /* TRANSLATORS: the window with one persona's jobs; its name */
        snprintf(title, sizeof title, _("Jobs of %s"), p->name);
    l->win = sx_window_new_named(app, "jobs", title, 1490, 680, 640, 400, paint, layout, l);
    l->win->on_key = on_key;
    l->win->on_close = on_close;
    l->win->on_destroy = destroyed;
    static const char *const NONE[] = { "" };
    l->list = sx_list_new(l->win, NONE, 0, -1);
    sx_widget_on_change(l->list, picked, l);
    sx_list_on_action(l->list, row_action, l);
    sx_list_on_menu(l->list, list_menu, l);
    l->empty = sx_label_new(l->win, _("Empty"), SX_LABEL_DIM);
    if (!all) {
        l->add = sx_button_new(l->win, _("New job"), SX_BUTTON_NORMAL);
        sx_button_set_icon(l->add, "list-add", _("New job"));
        sx_widget_on_change(l->add, add_clicked, l);
    }
    l->status = sx_label_new(l->win, "", SX_LABEL_DIM);
    l->head = sx_label_new(l->win, "", SX_LABEL_BOLD);
    const char *tabs[2] = { _("Runs"), _("Settings") };
    l->tabs = sx_tabs_new(l->win, tabs, 2, 0);
    sx_widget_on_change(l->tabs, tab_changed, l);
    l->runs = sx_list_new(l->win, NONE, 0, -1);
    sx_widget_on_change(l->runs, run_picked, l);
    l->runs_none = sx_label_new(l->win, "", SX_LABEL_DIM);
    build_form(l);
    blank_job(&l->ej);
    fill(l);
    if (l->n)                       /* the first job, until another is clicked */
        show_job(l, l->r[0].pid, l->r[0].j.id);
    else
        show_job(l, all ? "" : l->pid, "");
    set_tab(l, l->n ? TAB_RUNS : TAB_SETTINGS);
    l->timer = sx_after(app, 5000, tick, l);
}

void jobs_all_window(SxApp *app, void (*result)(const char *id, const char *file))
{
    open_list(&ALL, app, 1, NULL, result);
}

void jobs_persona_window(SxApp *app, const Persona *p, void (*result)(const char *id, const char *file))
{
    open_list(&ONE, app, 0, p, result);
}
