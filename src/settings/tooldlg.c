/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Tools: the window that makes a tool or changes one. Everything a tool file has: its name and
 * description, its category (one there is, or a new one), the commands that start and stop it,
 * the folder they run in, its address (Open), whether start and stop want a terminal window, the
 * tools stopped before it starts, and up to five actions of its own. Try runs a command now, in a
 * terminal window that stays until Enter, so it can be checked before it's saved. Delete (the
 * second click) removes the file. Lines slynx doesn't know stay in the file (tools.c). */
#include "../aicove/chooser.h"
#include "sys.h"
#include "tooldlg.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define MAX_CATS 16

typedef struct {
    SysDialog *d;
    Tool t;                         /* what it was (id, the lines we keep); a new one: zeroed */
    int is_new, armed, choosing;
    void (*done)(void);
    char cats[MAX_CATS][64];
    const char *cat_names[MAX_CATS + 1];
    int n_cats;
    SxWidget *name, *desc, *cat, *new_cat, *start, *stop, *folder, *address, *terminal, *not_with;
    SxWidget *stop_all, *not_with_model;
    SxWidget *label[TOOL_BUTTONS], *cmd[TOOL_BUTTONS], *del;
} Win;

static Win *W;                      /* one at a time */

enum { G_NEW_CAT = 1 };

static void on_cat(SxWidget *w, void *data)
{
    (void) data;
    if (W)
        form_show_group(sys_dialog_form(W->d), G_NEW_CAT, sx_dropdown_get(w) == W->n_cats);
}

/* Try: the command as it is now, in its folder, in a terminal window */
static void on_try(SxWidget *w, void *data)
{
    (void) w;
    if (!W)
        return;
    SxWidget *field = data;
    const char *c = sx_entry_get(field);
    if (!*c) {
        sys_dialog_status(W->d, _("Nothing to try: the command is empty."));
        return;
    }
    tool_terminal(c, sx_entry_get(W->folder));
    sys_dialog_status(W->d, _("It runs in a terminal window: Enter closes it when it's done."));
}

static void folder_chosen(SxApp *a, int code, const char *out, void *data)
{
    (void) a; (void) data;
    if (!W)
        return;
    W->choosing = 0;
    char p[1024] = "";
    if (code == 0 && out)
        snprintf(p, sizeof p, "%.*s", (int) strcspn(out, "\n"), out);
    struct stat st;
    if (!*p || stat(p, &st) != 0 || !S_ISDIR(st.st_mode))
        return;
    const char *h = getenv("HOME");
    size_t hl = h ? strlen(h) : 0;
    char shown[1100];                   /* ~/… as the files write it */
    if (hl && !strncmp(p, h, hl) && (p[hl] == '/' || !p[hl]))
        snprintf(shown, sizeof shown, "~%s", p + hl);
    else
        snprintf(shown, sizeof shown, "%s", p);
    sx_entry_set(W->folder, shown);
}

static void on_choose(SxWidget *w, void *data)
{
    (void) w; (void) data;
    if (!W || W->choosing)
        return;
    char start[1100];
    const char *now = sx_entry_get(W->folder), *h = getenv("HOME");
    if (*now == '~')
        snprintf(start, sizeof start, "%s%s", h ? h : "", now + 1);
    else
        snprintf(start, sizeof start, "%s", *now ? now : (h ? h : "/"));
    char *argv[] = { (char *) chooser_self(), "--choose", "folder", start, NULL };
    if (sx_run_async(sys_app(), argv, NULL, NULL, SX_RUN_QUIET, folder_chosen, NULL) >= 0)
        W->choosing = 1;
}

static int has_bar(const char *s)
{
    return strchr(s, '|') != NULL;
}

static void on_save(SxWidget *w, void *data)
{
    (void) w; (void) data;
    if (!W)
        return;
    Tool t = W->t;                      /* its id and the lines we keep */
    snprintf(t.title, sizeof t.title, "%s", sx_entry_get(W->name));
    snprintf(t.desc, sizeof t.desc, "%s", sx_entry_get(W->desc));
    int c = sx_dropdown_get(W->cat);
    snprintf(t.group, sizeof t.group, "%s", c >= 0 && c < W->n_cats ? W->cats[c] : sx_entry_get(W->new_cat));
    snprintf(t.start, sizeof t.start, "%s", sx_entry_get(W->start));
    snprintf(t.stop, sizeof t.stop, "%s", sx_entry_get(W->stop));
    snprintf(t.folder, sizeof t.folder, "%s", sx_entry_get(W->folder));
    snprintf(t.address, sizeof t.address, "%s", sx_entry_get(W->address));
    t.terminal = sx_check_get(W->terminal);
    snprintf(t.not_with, sizeof t.not_with, "%s", sx_entry_get(W->not_with));
    t.stop_all = sx_check_get(W->stop_all);
    t.not_with_model = sx_check_get(W->not_with_model);
    t.n_buttons = 0;
    for (int b = 0; b < TOOL_BUTTONS; b++) {
        const char *l = sx_entry_get(W->label[b]), *cm = sx_entry_get(W->cmd[b]);
        if (!*l && !*cm)
            continue;
        if (!*l || !*cm) {
            sys_dialog_status(W->d, _("An action needs both: what its button says and its command."));
            return;
        }
        if (has_bar(l)) {
            sys_dialog_status(W->d, _("An action's button can't have a | in it (the file uses it)."));
            return;
        }
        snprintf(t.button_label[t.n_buttons], sizeof t.button_label[0], "%s", l);
        snprintf(t.button_cmd[t.n_buttons], sizeof t.button_cmd[0], "%s", cm);
        t.n_buttons++;
    }
    if (!*t.title) {
        sys_dialog_status(W->d, _("It needs a name."));
        return;
    }
    if (!*t.group) {
        sys_dialog_status(W->d, _("Give the new category a name."));
        return;
    }
    if (!*t.start && !*t.address && !t.n_buttons) {
        sys_dialog_status(W->d, _("It needs something to do: a start command, an address or an action."));
        return;
    }
    char msg[600];
    if (!tool_save(&t, msg, sizeof msg)) {
        sys_dialog_status(W->d, msg);
        return;
    }
    char s[300];
    snprintf(s, sizeof s, W->is_new ? _("\"%s\" is a new tool now.") : _("\"%s\" is saved."), t.title);
    void (*done)(void) = W->done;
    sys_dialog_close(W->d);
    sys_status(s);
    if (done)
        done();
}

static void on_delete(SxWidget *w, void *data)
{
    (void) data;
    if (!W)
        return;
    if (!W->armed) {
        W->armed = 1;
        sx_button_set_text(w, _("Really delete?"));
        sys_dialog_status(W->d, _("Click again to delete this tool (its file goes; what it started keeps running)."));
        return;
    }
    char s[300];
    if (!tool_delete(&W->t)) {
        sys_dialog_status(W->d, _("Couldn't delete it."));
        return;
    }
    snprintf(s, sizeof s, _("\"%s\" is deleted."), W->t.title);
    void (*done)(void) = W->done;
    sys_dialog_close(W->d);
    sys_status(s);
    if (done)
        done();
}

static void on_close(SxWidget *w, void *data)
{
    (void) w;
    sys_dialog_close(data);
}

static void gone(SysDialog *d, void *data)
{
    (void) d;
    if (W == data)
        W = NULL;
    free(data);
}

/* a field the whole line wide, with Try after it */
static void command_line(SysForm *f, const char *label, SxWidget *field)
{
    SxWidget *t = sx_button_new(form_window(f), _("Try"), SX_BUTTON_NORMAL);
    sx_widget_on_change(t, on_try, field);
    SxWidget *line[] = { field, t };
    form_line(f, label, line, 2);
}

void tool_window_open(const Tool *t, const Tool *all, int n, void (*done)(void))
{
    if (W) {
        sys_dialog_raise(W->d);
        return;
    }
    Win *w = calloc(1, sizeof *w);
    w->is_new = t == NULL;
    if (t)
        w->t = *t;
    w->done = done;
    char title[200];
    snprintf(title, sizeof title, "%s", t ? t->title : "");
    w->d = sys_dialog_new(t ? N_("Edit tool") : N_("New tool"),
                          t ? title : _("Something you start and stop here: a local site, a server, a tunnel, an AI helper …"),
                          720, 760, gone, w);
    if (!w->d) {
        free(w);
        return;
    }
    W = w;
    SysForm *f = sys_dialog_form(w->d);
    SxWindow *win = form_window(f);
    /* the categories there are, then "New category…" */
    for (int i = 0; i < n && w->n_cats < MAX_CATS; i++) {
        int seen = 0;
        for (int k = 0; k < w->n_cats; k++)
            seen |= !strcmp(w->cats[k], all[i].group);
        if (!seen)
            snprintf(w->cats[w->n_cats++], sizeof w->cats[0], "%s", all[i].group);
    }
    int pick = w->n_cats;               /* none yet: a new one */
    for (int k = 0; k < w->n_cats; k++) {
        w->cat_names[k] = w->cats[k];
        if (t && !strcmp(w->cats[k], t->group))
            pick = k;
    }
    if (!t && w->n_cats)
        pick = 0;
    w->cat_names[w->n_cats] = N_("New category…");

    form_heading(f, N_("The tool"));
    w->name = sx_entry_new(win, t ? t->title : "", _("what it's called in the list"));
    sx_entry_chars(w->name, 40);
    form_row(f, N_("Name"), w->name);
    w->desc = sx_entry_new(win, t ? t->desc : "", _("a line under it (optional)"));
    sx_entry_chars(w->desc, 52);
    form_row(f, N_("Description"), w->desc);
    w->cat = sx_dropdown_new(win, w->cat_names, w->n_cats + 1, pick);
    sx_widget_on_change(w->cat, on_cat, NULL);
    form_row(f, N_("Category"), w->cat);
    form_group(f, G_NEW_CAT);
    w->new_cat = sx_entry_new(win, "", _("its name: a tab on the Tools page"));
    sx_entry_chars(w->new_cat, 30);
    form_row(f, N_("New category"), w->new_cat);
    form_group(f, 0);

    form_heading(f, N_("Starting and stopping"));
    form_text(f, _("Commands for the shell (sh -c), run in the folder below. A start command with no stop "
                   "command is kept running by AIcove: Stop ends it, Log shows what it says."));
    w->start = sx_entry_new(win, t ? t->start : "", _("e.g. python3 -m http.server 8000"));
    sx_entry_chars(w->start, 44);
    command_line(f, N_("Start"), w->start);
    w->stop = sx_entry_new(win, t ? t->stop : "", _("empty: AIcove stops what it started"));
    sx_entry_chars(w->stop, 44);
    command_line(f, N_("Stop"), w->stop);
    w->folder = sx_entry_new(win, t ? t->folder : "", _("where they run (empty: your home)"));
    sx_entry_chars(w->folder, 40);
    SxWidget *choose = sx_button_new(win, _("Choose…"), SX_BUTTON_NORMAL);
    sx_widget_on_change(choose, on_choose, NULL);
    SxWidget *fl[] = { w->folder, choose };
    form_line(f, N_("Folder"), fl, 2);
    w->address = sx_entry_new(win, t ? t->address : "", _("http://localhost:8000, or host:port (Open, and whether it runs)"));
    sx_entry_chars(w->address, 52);
    form_row(f, N_("Address"), w->address);
    w->terminal = sx_check_new(win, _("Start and stop in a terminal window (for sudo, or when it asks something)"),
                               t && t->terminal);
    form_wide(f, w->terminal);
    w->not_with = sx_entry_new(win, t ? t->not_with : "", _("file names of other tools, with commas"));
    sx_entry_chars(w->not_with, 52);
    form_row(f, N_("Stop first"), w->not_with);
    w->stop_all = sx_check_new(win, _("Stop all stops it too"), t && t->stop_all);
    form_wide(f, w->stop_all);
    w->not_with_model = sx_check_new(win, _("Never on together with a model loaded here: starting it stops the model, "
                                            "loading a model stops it (one GPU's memory)"), t && t->not_with_model);
    form_wide(f, w->not_with_model);
    form_text(f, _("Those are stopped before this one starts (two that want the same port or the GPU)."));

    form_heading(f, N_("Actions"));
    form_text(f, _("Buttons of its own on its row (Logs, Deploy, Back up …): each runs its command in a terminal "
                   "window."));
    for (int b = 0; b < TOOL_BUTTONS; b++) {
        int have = t && b < t->n_buttons;
        w->label[b] = sx_entry_new(win, have ? t->button_label[b] : "", _("its button"));
        sx_entry_chars(w->label[b], 12);
        w->cmd[b] = sx_entry_new(win, have ? t->button_cmd[b] : "", _("its command"));
        sx_entry_chars(w->cmd[b], 32);
        SxWidget *tr = sx_button_new(win, _("Try"), SX_BUTTON_NORMAL);
        sx_widget_on_change(tr, on_try, w->cmd[b]);
        SxWidget *line[] = { w->label[b], w->cmd[b], tr };
        static const char *const NAMES[] = { N_("Action 1"), N_("Action 2"), N_("Action 3"), N_("Action 4"),
                                             N_("Action 5") };
        form_line(f, NAMES[b], line, 3);
    }
    if (t && *t->extra)
        form_text(f, _("Its file has more lines AIcove doesn't show: they stay as they are."));

    if (t) {
        w->del = sys_dialog_button(w->d, _("Delete"), SX_BUTTON_DANGER, on_delete);
    }
    sys_dialog_button(w->d, _("Close"), SX_BUTTON_NORMAL, on_close);
    sys_dialog_button(w->d, t ? _("Save") : _("Create"), SX_BUTTON_ACCENT, on_save);
    sys_dialog_ready(w->d);
    form_show_group(f, G_NEW_CAT, pick == w->n_cats);
    sx_window_focus(win, w->name);
}
