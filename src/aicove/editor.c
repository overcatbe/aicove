/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A persona's own window, one per persona (several can be open, the chat stays), as big as slynxsys
 * and filling its width: two columns like slynxsys's pages, built with slynxsys's own form and dialog
 * (form.c, dialog.c are compiled in, as roothelper does with json.c). Left: name and picture, model,
 * settings; right: prompt and memory:
 *
 *   Name and picture    its name, its face (cut square, kept small as picture.png)
 *   Prompt              who it is: your words, only yours
 *   Memory              About me, Story so far, World, Style and rules: one memory per line
 *   Machines            which machines it may reach: this one, and the Hosts in ~/.ssh/config
 *   Model               which of slynxsys's models it likes to run on
 *   Settings            for all models, or for one model only (models/<model>.txt): empty is the
 *                       model's own
 *
 * Nothing is written until Save; Revert reads it all back from the files. Closing with changes not
 * saved asks. Everything is in the persona's folder as plain text (persona.c), so a file changed by
 * hand shows here the next time the window opens. */
#define _GNU_SOURCE
#include "chooser.h"
#include "editor.h"
#include "persona.h"
#include "voice.h"
#include "files.h"
#include "machines.h"
#include "knowledge.h"
#include "../settings/sys.h"
#include "../settings/remote.h"
#include <X11/keysym.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

enum { F_NAME, F_PROMPT, F_MEMORY, F_MACHINES, F_MODEL, F_RATINGS, F_SETTINGS, N_FOLD };
static const char *const FOLD_TITLES[N_FOLD] = {
    N_("Name and picture"), N_("Prompt"), N_("Memory"), N_("Machines"), N_("Model"), N_("Ratings"), N_("Settings"),
};
#define MAX_MODELS 64
#define MAX_HOSTS 33                /* this machine and 32 from ~/.ssh/config */

typedef struct Editor Editor;
struct Editor {
    Editor *next;
    SysDialog *d;
    SysForm *f;
    SxWindow *win;
    char id[128];
    Persona p;                      /* as saved */
    void (*saved)(const char *old_id, const char *id);
    int loading;                    /* filling the widgets: their changes are not changes */
    int choosing;                   /* millerSX is open to choose a picture */
    SxWidget *name, *face, *pic_choose, *pic_drop, *pic_note, *prompt, *memory[N_MEMORY];
    SxWidget *lora, *trigger;       /* its LoRA and trigger word (its face in pictures of it) */
    SxWidget *voice;                /* its voice (the voice server's profiles) */
    SxWidget *files;                /* this machine's files: none, read, write */
    char voices[66][96];
    int n_voices;
    char lora_files[66][200];
    int n_loras;
    /* models: slynxsys's, a tick each */
    int n_models;
    char mids[MAX_MODELS][64], mnames[MAX_MODELS][128];
    SxWidget *mcheck[MAX_MODELS];
    /* machines: "here" and ~/.ssh/config's Hosts, a tick each */
    int n_hosts;
    char hosts[MAX_HOSTS][64];
    SxWidget *hcheck[MAX_HOSTS];
    SxWidget *key_make, *key_copy, *key_note;   /* AIcove's own key for the other machines */
    SxWidget *mcommands;            /* Look only, or commands after your yes too */
    /* settings: for all models (0) or one (1 + its index); what's typed is kept per choice */
    SxWidget *scope, *knob[32];
    int shown;
    PersonaSettings sets[MAX_MODELS + 1];
    SxWidget *revert, *save;
    char pic_from[1100];            /* a picture chosen, saved with Save */
    int pic_drop_now;               /* ✕ clicked: the face goes with Save */
};

static Editor *EDITORS;

static Editor *find(const char *id)
{
    for (Editor *e = EDITORS; e; e = e->next)
        if (!strcmp(e->id, id))
            return e;
    return NULL;
}

int editor_is_open(const char *id)
{
    return find(id) != NULL;
}

/* ---- the face: a small square picture, or the name's first letter ---- */
typedef struct {
    SxWidget base;
    SxImage *im;
    char letter[8];
} Face;

static void face_paint(SxWidget *w, SxCanvas *c)
{
    Face *f = (Face *) w;
    SxTheme *t = &w->win->app->theme;
    int r = sx_px(w->win->app, 6);
    if (f->im) {
        sx_image_draw(c, f->im, w->x, w->y, w->w, w->h);
        return;
    }
    sx_rrect(c, &t->sidebar, w->x, w->y, w->w, w->h, r);
    int tw = sx_text_width(w->win->app, w->win->app->font_bold, f->letter);
    sx_text(c, w->win->app->font_bold, &t->dim, w->x + (w->w - tw) / 2,
            w->y + (w->h - sx_font_height(w->win->app->font_bold)) / 2, f->letter);
}

static void face_size(SxWidget *w, int *width, int *height)
{
    *width = *height = sx_px(w->win->app, 96);
}

static void face_destroy(SxWidget *w)
{
    Face *f = (Face *) w;
    if (f->im)
        sx_image_free(f->im);
}

static const SxClass FACE = { .name = "face", .paint = face_paint, .size = face_size, .destroy = face_destroy };

static SxWidget *face_new(SxWindow *win)
{
    Face *f = calloc(1, sizeof *f);
    if (!f)
        return NULL;
    f->base.cls = &FACE;
    f->base.visible = 1;
    sx_window_add(win, &f->base);
    return &f->base;
}

/* path NULL or "": the letter of name */
static void face_set(SxWidget *w, const char *path, const char *name)
{
    Face *f = (Face *) w;
    if (f->im)
        sx_image_free(f->im);
    f->im = path && *path ? sx_pic_load(w->win->app, path, sx_px(w->win->app, 96)) : NULL;
    *f->letter = 0;
    if (name && *name) {            /* the whole first character (UTF-8) */
        int n = 1;
        while (name[n] && ((unsigned char) name[n] & 0xc0) == 0x80 && n < 4)
            n++;
        snprintf(f->letter, sizeof f->letter, "%.*s", n, name);
    }
    sx_widget_redraw(w);
}

/* ---- changes ---- */
static void update_buttons(Editor *e)
{
    int dirty = form_dirty(e->f);
    sx_widget_disable(e->save, !dirty);
    sx_widget_disable(e->revert, !dirty);
}

static void touched(SxWidget *w, void *data)
{
    (void) w;
    Editor *e = data;
    if (e->loading)
        return;
    form_changed(e->f);
    sys_dialog_status(e->d, "");
    update_buttons(e);
}

/* ---- the settings shown: what's typed goes into its set first ---- */
static void store_shown(Editor *e)
{
    PersonaSettings *s = &e->sets[e->shown];
    for (int k = 0; k < N_PERSONA_KNOBS; k++) {
        const char *v;
        char buf[64];
        if (PERSONA_KNOBS[k].kind == 2) {
            int c = sx_dropdown_get(e->knob[k]);
            v = c == 1 ? "on" : c == 2 ? "off" : "";
        } else {
            snprintf(buf, sizeof buf, "%s", sx_entry_get(e->knob[k]));
            sx_trim(buf);
            v = buf;
        }
        settings_put(s, PERSONA_KNOBS[k].key, v);
    }
}

static void fill_shown(Editor *e)
{
    int was = e->loading;
    e->loading = 1;
    const PersonaSettings *s = &e->sets[e->shown];
    for (int k = 0; k < N_PERSONA_KNOBS; k++) {
        const char *v = settings_get(s, PERSONA_KNOBS[k].key);
        if (PERSONA_KNOBS[k].kind == 2)
            sx_dropdown_set(e->knob[k], v && !strcasecmp(v, "on") ? 1 : v && !strcasecmp(v, "off") ? 2 : 0);
        else if (PERSONA_KNOBS[k].step > 0)     /* a slider and its box */
            form_knob_set(e->knob[k], v ? v : "");
        else
            sx_entry_set(e->knob[k], v ? v : "");
    }
    e->loading = was;
}

static void scope_changed(SxWidget *w, void *data)
{
    Editor *e = data;
    store_shown(e);
    e->shown = sx_dropdown_get(w);
    fill_shown(e);
    sx_window_relayout(e->win);
}

/* ---- reading it all from the files into the widgets ---- */
static int model_listed(const char *models, const char *id)
{
    char list[512];
    snprintf(list, sizeof list, "%s", models);
    for (char *save = NULL, *one = strtok_r(list, ",", &save); one; one = strtok_r(NULL, ",", &save))
        if (!strcasecmp(sx_trim(one), id))
            return 1;
    return 0;
}

/* "a, b": the ids whose tick is on, then the ones in had that have no tick here (kept as written) */
static void ticked_list(char *out, size_t n, char (*ids)[64], SxWidget **checks, int count, const char *had)
{
    char list[512];
    *out = 0;
    for (int i = 0; i < count; i++)
        if (sx_check_get(checks[i])) {
            size_t l = strlen(out);
            snprintf(out + l, n - l, "%s%s", l ? ", " : "", ids[i]);
        }
    snprintf(list, sizeof list, "%s", had);
    for (char *save = NULL, *one = strtok_r(list, ",", &save); one; one = strtok_r(NULL, ",", &save)) {
        sx_trim(one);
        int known = 0;
        for (int i = 0; i < count && !known; i++)
            known = !strcasecmp(one, ids[i]);
        if (*one && !known) {
            size_t l = strlen(out);
            snprintf(out + l, n - l, "%s%s", l ? ", " : "", one);
        }
    }
}

static void fill(Editor *e)
{
    e->loading = 1;
    Persona *p = &e->p;
    sx_entry_set(e->name, p->name);
    face_set(e->face, p->picture, p->name);
    *e->pic_from = 0;
    e->pic_drop_now = 0;
    sx_widget_disable(e->pic_drop, !*p->picture);
    sx_code_set(e->prompt, p->prompt);
    {                               /* its LoRA: from the list, its trigger word beside it */
        char file[300] = "", trig[200] = "";
        sscanf(p->lora, "%299s %199s", file, trig);
        int pick = 0;
        for (int i = 0; i < e->n_loras; i++)
            if (*file && !strcmp(e->lora_files[i], file))
                pick = i + 1;
        sx_dropdown_set(e->lora, pick);
        sx_entry_set(e->trigger, trig);
    }
    {
        int pick = 0;
        for (int i = 0; i < e->n_voices; i++)
            if (*p->voice && !strcmp(e->voices[i], p->voice))
                pick = i + 1;
        sx_dropdown_set(e->voice, pick);
    }
    sx_dropdown_set(e->files, !strcmp(p->files, "read") ? 1 : !strcmp(p->files, "write") ? 2 : 0);
    sx_dropdown_set(e->mcommands, p->machine_commands ? 1 : 0);
    for (int m = 0; m < N_MEMORY; m++) {
        char *t = persona_memory_read(p, m);
        sx_code_set(e->memory[m], t ? t : "");
        free(t);
    }
    for (int i = 0; i < e->n_models; i++)
        sx_check_set(e->mcheck[i], model_listed(p->models, e->mids[i]));
    for (int i = 0; i < e->n_hosts; i++)
        sx_check_set(e->hcheck[i], model_listed(p->machines, e->hosts[i]));
    e->sets[0] = p->set;
    for (int i = 0; i < e->n_models; i++)
        persona_model_settings_read(p, e->mids[i], &e->sets[i + 1]);
    fill_shown(e);
    char title[300];
    snprintf(title, sizeof title, _("Persona: %s"), p->name);
    sx_set_title(e->win->app, e->win->win, title);
    e->loading = 0;
    form_clean(e->f);
    update_buttons(e);
}

/* read anew from its folder; 0: it's gone */
static int reload(Editor *e)
{
    Persona fresh;
    if (!persona_load(e->id, &fresh))
        return 0;
    persona_free(&e->p);
    e->p = fresh;
    fill(e);
    return 1;
}

/* ---- the picture ---- */
static void picture_chosen(SxApp *a, int code, const char *out, void *data)
{
    (void) a;
    const char *id = data;
    Editor *e = find(id);
    free(data);
    if (!e)
        return;
    e->choosing = 0;
    char path[1024] = "";
    if (code == 0 && out)
        snprintf(path, sizeof path, "%.*s", (int) strcspn(out, "\n"), out);
    if (!*path)
        return;
    if (!sx_pic_is_picture(path)) {
        sys_dialog_status(e->d, _("Not a picture (PNG, JPEG, WebP, SVG)."));
        return;
    }
    snprintf(e->pic_from, sizeof e->pic_from, "%s", path);
    e->pic_drop_now = 0;
    face_set(e->face, path, e->p.name);
    sx_widget_disable(e->pic_drop, 0);
    touched(NULL, e);
}

static void choose_picture(SxWidget *w, void *data)
{
    (void) w;
    Editor *e = data;
    if (e->choosing)
        return;
    const char *home = getenv("HOME");
    char start[1024];
    struct stat st;
    snprintf(start, sizeof start, "%s/Pictures", home ? home : "");
    if (stat(start, &st) != 0 || !S_ISDIR(st.st_mode))
        snprintf(start, sizeof start, "%s", home ? home : "/");
    char *argv[] = { (char *) chooser_self(), "--choose", "file", start, NULL };
    char *id = strdup(e->id);
    if (id && sx_run_async(e->win->app, argv, NULL, NULL, SX_RUN_QUIET, picture_chosen, id) >= 0)
        e->choosing = 1;
    else
        free(id);
}

static void drop_picture(SxWidget *w, void *data)
{
    (void) w;
    Editor *e = data;
    *e->pic_from = 0;
    e->pic_drop_now = 1;
    face_set(e->face, NULL, e->p.name);
    sx_widget_disable(e->pic_drop, 1);
    touched(NULL, e);
}

/* ---- saving ---- */
/* a number that fits its kind, or empty: 1 */
static int value_ok(int kind, const char *v)
{
    if (!v || !*v || kind == 2)
        return 1;
    SxJson *num = sx_json_parse(v, (size_t) -1, NULL);
    int ok = sx_json_is(num, SX_JSON_NUMBER) && (kind == 1 || !strpbrk(v, ".eE"));
    sx_json_free(num);
    return ok;
}

static int save(Editor *e)
{
    store_shown(e);
    char name[128];
    snprintf(name, sizeof name, "%s", sx_entry_get(e->name));
    sx_trim(name);
    if (!*name) {
        sys_dialog_status(e->d, _("It needs a name."));
        return 0;
    }
    for (int s = 0; s <= e->n_models; s++)
        for (int k = 0; k < N_PERSONA_KNOBS; k++) {
            const char *v = settings_get(&e->sets[s], PERSONA_KNOBS[k].key);
            if (value_ok(PERSONA_KNOBS[k].kind, v))
                continue;
            char msg[400];
            /* TRANSLATORS: a setting's name, what was typed, all models or a model's name */
            snprintf(msg, sizeof msg, _("%s: \"%s\" isn't a %s (%s)."), _(PERSONA_KNOBS[k].label), v,
                     PERSONA_KNOBS[k].kind == 0 ? _("whole number") : _("number"),
                     s == 0 ? _("all models") : e->mnames[s - 1]);
            sys_dialog_status(e->d, msg);
            return 0;
        }
    Persona p = e->p;               /* the same id, folder, picture, other lines */
    snprintf(p.name, sizeof p.name, "%s", name);
    /* models and machines: the ticked ones, and any written there that aren't shown (kept) */
    ticked_list(p.models, sizeof p.models, e->mids, e->mcheck, e->n_models, e->p.models);
    ticked_list(p.machines, sizeof p.machines, e->hosts, e->hcheck, e->n_hosts, e->p.machines);
    p.machine_commands = sx_dropdown_get(e->mcommands) == 1;
    int lk = sx_dropdown_get(e->lora);
    if (lk > 0 && lk <= e->n_loras) {
        char trig[200];
        snprintf(trig, sizeof trig, "%s", sx_entry_get(e->trigger));
        sx_trim(trig);
        snprintf(p.lora, sizeof p.lora, "%.180s%s%.100s", e->lora_files[lk - 1], *trig ? " " : "", trig);
    } else {
        *p.lora = 0;
    }
    int vk = sx_dropdown_get(e->voice);
    snprintf(p.voice, sizeof p.voice, "%s", vk > 0 && vk <= e->n_voices ? e->voices[vk - 1] : "");
    int fk = sx_dropdown_get(e->files);
    snprintf(p.files, sizeof p.files, "%s", fk == 1 ? "read" : fk == 2 ? "write" : "");
    char *prompt = sx_code_get(e->prompt);
    p.prompt = prompt ? prompt : (char *) "";
    sx_trim(p.prompt);
    p.set = e->sets[0];
    int err = persona_save(&p);
    free(prompt);
    for (int m = 0; m < N_MEMORY && !err; m++) {
        char *t = sx_code_get(e->memory[m]);
        err = persona_memory_write(&p, m, t ? t : "");
        free(t);
    }
    for (int i = 0; i < e->n_models && !err; i++)
        err = persona_model_settings_write(&p, e->mids[i], &e->sets[i + 1]);
    if (!err && *e->pic_from)
        err = persona_set_picture(&e->p, e->pic_from);
    else if (!err && e->pic_drop_now)
        err = persona_drop_picture(&e->p);
    /* a new name: the folder follows it (everything in it goes along) */
    char old_id[128];
    snprintf(old_id, sizeof old_id, "%s", e->id);
    if (!err && strcmp(e->p.name, name)) {
        snprintf(e->p.name, sizeof e->p.name, "%s", name);
        err = persona_rename_folder(&e->p);
        if (!err)
            snprintf(e->id, sizeof e->id, "%s", e->p.id);
    }
    if (err) {
        char msg[400];
        snprintf(msg, sizeof msg, _("Couldn't save: %s"), strerror(err));
        sys_dialog_status(e->d, msg);
        return 0;
    }
    reload(e);
    sys_dialog_status(e->d, _("Saved."));
    if (e->saved)
        e->saved(old_id, e->id);
    return 1;
}

static void save_clicked(SxWidget *w, void *data)
{
    (void) w;
    save(sys_dialog_data(data));
}

static void revert_clicked(SxWidget *w, void *data)
{
    (void) w;
    Editor *e = sys_dialog_data(data);
    if (reload(e))
        sys_dialog_status(e->d, _("Reverted."));
    else
        sys_dialog_status(e->d, _("Its folder is gone."));
}

/* ---- closing: changes not saved ask first ---- */
static void close_answer(int button, void *data)
{
    const char *id = data;
    Editor *e = find(id);
    free(data);
    if (!e)
        return;
    if (button == 1 || (button == 2 && save(e)))
        sys_dialog_close(e->d);
}

static void ask_close(Editor *e)
{
    if (!form_dirty(e->f)) {
        sys_dialog_close(e->d);
        return;
    }
    static const char *const B[] = { N_("Keep editing"), N_("Don't save"), N_("Save") };
    const char *b[3] = { _(B[0]), _(B[1]), _(B[2]) };
    char text[400];
    snprintf(text, sizeof text, _("%s isn't saved."), e->p.name);
    char *id = strdup(e->id);
    if (id)
        sx_ask(e->win->app, e->win, _("Not saved"), text, b, 3, close_answer, id);
}

static void on_close(SxWindow *w, void *data)
{
    (void) w;
    ask_close(sys_dialog_data(data));
}

static int on_key(SxWindow *w, KeySym ks, unsigned state, void *data)
{
    (void) w;
    Editor *e = sys_dialog_data(data);
    if (ks == XK_Escape) {
        ask_close(e);
        return 1;
    }
    if ((state & ControlMask) && (ks == XK_s || ks == XK_S)) {
        if (form_dirty(e->f))
            save(e);
        return 1;
    }
    return 0;
}

static void gone(SysDialog *d, void *data)
{
    (void) d;
    Editor *e = data;
    for (Editor **at = &EDITORS; *at; at = &(*at)->next)
        if (*at == e) {
            *at = e->next;
            break;
        }
    persona_free(&e->p);
    free(e);
}

void editor_close(const char *id)
{
    Editor *e = find(id);
    if (e)
        sys_dialog_close(e->d);
}

/* ---- the key for other machines (machines.c): made here, its line copied for authorized_keys ---- */
static void key_show(Editor *e)
{
    char line[2100];
    int have = machines_key_line(line, sizeof line);
    sx_widget_show(e->key_make, !have);
    sx_widget_show(e->key_copy, have);
    sx_label_set(e->key_note, have ? "~/.ssh/aicove_machines_ed25519" : _("None yet: it reaches this machine only"));
    sx_window_relayout(e->win);
}

static void key_make_clicked(SxWidget *w, void *data)
{
    (void) w;
    Editor *e = data;
    char why[400];
    if (machines_key_make(why, sizeof why))
        sys_dialog_status(e->d, why);
    key_show(e);
}

static void key_copy_clicked(SxWidget *w, void *data)
{
    (void) w;
    Editor *e = data;
    char line[2100];
    if (machines_key_line(line, sizeof line)) {
        sx_clip_set(e->win->app, line, 0);
        sys_dialog_status(e->d, _("Copied: its line for ~/.ssh/authorized_keys"));
    }
}

/* ---- the sections: two columns like slynxsys's pages, everything in view ---- */
static void section(Editor *e, int i, int col)
{
    form_column(e->f, col);
    form_heading(e->f, FOLD_TITLES[i]);
}

/* the boxes' heights as you dragged them, the same for every persona:
 * ~/.local/state/aicove/heights, "prompt 420" a line (none: growing with the window) */
static void heights_path(char *out, size_t n)
{
    const char *home = getenv("HOME");
    snprintf(out, n, "%s/.local/state/aicove/heights", home ? home : "");
}

static int height_of(const char *key)
{
    char path[1100], line[200], k[100];
    int h = 0, v;
    heights_path(path, sizeof path);
    FILE *f = fopen(path, "re");
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, "%99s %d", k, &v) == 2 && !strcmp(k, key))
            h = v;
    if (f)
        fclose(f);
    return h;
}

static void resized(SxWidget *control, int height, void *data)
{
    Editor *e = data;
    const char *key = control == e->prompt ? "prompt" : NULL;
    for (int m = 0; !key && m < N_MEMORY; m++)
        if (control == e->memory[m])
            key = MEMORY_FILES[m];
    if (!key)
        return;
    const char *keys[1 + N_MEMORY] = { "prompt" };
    int hs[1 + N_MEMORY];
    for (int m = 0; m < N_MEMORY; m++)
        keys[1 + m] = MEMORY_FILES[m];
    for (int i = 0; i < 1 + N_MEMORY; i++)
        hs[i] = !strcmp(keys[i], key) ? height : height_of(keys[i]);
    char path[1100], tmp[1200];
    heights_path(path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    if (sx_mkdirs_for(path, 0755))
        return;
    FILE *f = fopen(tmp, "we");
    if (!f)
        return;
    for (int i = 0; i < 1 + N_MEMORY; i++)
        if (hs[i] > 0)
            fprintf(f, "%s %d\n", keys[i], hs[i]);
    if (fclose(f) || rename(tmp, path))
        unlink(tmp);
}

static SxWidget *text_field(Editor *e)
{
    SxWidget *c = sx_code_new(e->win);
    sx_code_lang(c, "text.txt");
    sx_code_wrap(c, 1);
    sx_widget_on_change(c, touched, e);
    return c;
}

/* 👍 and 👎 under its answers (ratings.txt: "date model up|down" a line), counted per model,
 * the most liked first; a model by the name slynxsys gives it */
typedef struct {
    char model[300];
    int up, down;
} Rated;

static int by_liked(const void *a, const void *b)
{
    const Rated *x = a, *y = b;
    int dx = x->up - x->down, dy = y->up - y->down;
    if (dx != dy)
        return dy - dx;
    return (y->up + y->down) - (x->up + x->down);
}

static void ratings(Editor *e)
{
    char path[1300];
    snprintf(path, sizeof path, "%s/ratings.txt", e->p.dir);
    FILE *fp = fopen(path, "re");
    Rated r[MAX_MODELS];
    int n = 0;
    char line[600];
    while (fp && fgets(line, sizeof line, fp)) {
        line[strcspn(line, "\n")] = 0;
        char *sp = strchr(line, ' '), *last = strrchr(line, ' ');
        if (!sp || last == sp)
            continue;
        int up = !strcmp(last + 1, "up");
        if (!up && strcmp(last + 1, "down"))
            continue;
        *last = 0;
        const char *model = sp + 1;
        int k = 0;
        while (k < n && strcmp(r[k].model, model))
            k++;
        if (k == n) {
            if (n == MAX_MODELS)
                continue;
            snprintf(r[n].model, sizeof r[n].model, "%s", model);
            r[n].up = r[n].down = 0;
            n++;
        }
        if (up)
            r[k].up++;
        else
            r[k].down++;
    }
    if (fp)
        fclose(fp);
    if (!n) {
        form_text(e->f, N_("None yet: 👍 and 👎 under its answers count here, for the model that wrote them."));
        return;
    }
    qsort(r, (size_t) n, sizeof *r, by_liked);
    for (int k = 0; k < n; k++) {
        const char *name = NULL;
        for (int i = 0; i < e->n_models && !name; i++)
            if (slynx_model_is(e->mids[i], r[k].model))
                name = e->mnames[i];
        char shown[300], text[400];
        if (!name) {                /* not one of slynxsys's: its file's name without .gguf */
            const char *b = strrchr(r[k].model, '/') ? strrchr(r[k].model, '/') + 1 : r[k].model;
            snprintf(shown, sizeof shown, "%s", b);
            size_t l = strlen(shown);
            if (l > 5 && !strcasecmp(shown + l - 5, ".gguf"))
                shown[l - 5] = 0;
            name = shown;
        }
        snprintf(text, sizeof text, "👍 %d  ·  👎 %d", r[k].up, r[k].down);
        form_row(e->f, name, sx_label_new(e->win, text, SX_LABEL_NORMAL));
    }
}

/* ---- File access (for all personas): ~/AIcove/access.txt ---- */
typedef struct {
    SysDialog *d;
    SxWidget *read, *write, *never, *system;
} Access;
static Access *ACCESS;

static void access_gone(SysDialog *d, void *data)
{
    (void) d;
    free(data);
    ACCESS = NULL;
}

static void access_save(SxWidget *w, void *data)
{
    (void) w;
    Access *a = sys_dialog_data(data);
    FilesAccess fa = { 0 };
    snprintf(fa.read, sizeof fa.read, "%s", sx_textbox_get(a->read));
    snprintf(fa.write, sizeof fa.write, "%s", sx_textbox_get(a->write));
    snprintf(fa.never, sizeof fa.never, "%s", sx_textbox_get(a->never));
    fa.system = sx_check_get(a->system);
    if (files_access_save(&fa) == 0)
        sys_dialog_close(a->d);
    else
        sys_dialog_status(a->d, _("Couldn't save it."));
}

static void access_open(SxWidget *w, void *data)
{
    (void) w;
    (void) data;
    if (ACCESS) {
        sys_dialog_raise(ACCESS->d);
        return;
    }
    Access *a = calloc(1, sizeof *a);
    if (!a)
        return;
    a->d = sys_dialog_new(N_("File access for the AIs"), NULL, 620, 600, access_gone, a);
    if (!a->d) {
        free(a);
        return;
    }
    ACCESS = a;
    FilesAccess fa;
    files_access_load(&fa);
    SysForm *f = sys_dialog_form(a->d);
    form_full_width(f);
    SxWindow *win = form_window(f);
    form_text(f, N_("For the personas that have file access (persona window, Files). One folder a line."));
    form_heading(f, N_("May read"));
    a->read = sx_textbox_new(win, fa.read, 3);
    form_tall(f, a->read, 70);
    form_heading(f, N_("May also write in"));
    form_text(f, N_("Folders they may create and change text files in. Every single change is shown to you in the "
                    "chat and only happens after your OK; the old version is kept."));
    a->write = sx_textbox_new(win, fa.write, 3);
    form_tall(f, a->write, 70);
    form_heading(f, N_("System files"));
    a->system = sx_check_new(win, _("May read system files"), fa.system);
    form_wide(f, a->system);
    form_text(f, N_("Read only: /etc, /var/log, /proc, /sys, /usr, /boot and the like, so a model can look at the "
                    "machine and explain. They can never be changed, and no commands are run."));
    form_heading(f, N_("Never read"));
    form_text(f, N_("On top of what is always off limits (keys, password stores, browser profiles): more folders, "
                    "or name patterns such as *.sql."));
    a->never = sx_textbox_new(win, fa.never, 3);
    form_tall(f, a->never, 70);
    sys_dialog_button(a->d, N_("Save"), SX_BUTTON_ACCENT, access_save);
    sys_dialog_ready(a->d);
}

/* its own folder: knowledge and notes made, then opened */
static void own_open(SxWidget *w, void *data)
{
    (void) w;
    Editor *e = data;
    if (!*e->p.dir)
        return;
    char sub[1200];
    snprintf(sub, sizeof sub, "%s/knowledge", e->p.dir);
    sx_mkdirs(sub, 0755);
    snprintf(sub, sizeof sub, "%s/notes", e->p.dir);
    sx_mkdirs(sub, 0755);
    char *argv[] = { "xdg-open", e->p.dir, NULL };   /* the desktop\'s file manager */
    sx_spawn(argv, NULL);
}

static void build(Editor *e)
{
    SysForm *f = e->f;
    SxWindow *win = e->win;

    section(e, F_NAME, 0);
    e->name = sx_entry_new(win, "", _("its name"));
    sx_entry_live(e->name, 1);
    sx_entry_chars(e->name, 30);
    sx_widget_on_change(e->name, touched, e);
    form_row(f, _("Name"), e->name);
    e->face = face_new(win);
    e->pic_choose = sx_button_new(win, _("Choose…"), SX_BUTTON_NORMAL);
    sx_widget_on_change(e->pic_choose, choose_picture, e);
    e->pic_drop = sx_button_new(win, _("No picture"), SX_BUTTON_NORMAL);
    sx_widget_on_change(e->pic_drop, drop_picture, e);
    SxWidget *pic_line[] = { e->face, e->pic_choose, e->pic_drop };
    form_line(f, _("Picture"), pic_line, 3);
    {                               /* its LoRA: slynxsys's LoRA folder, plus its own when it isn't there */
        char files[64][200], file[300] = "";
        int n = loras_list(files, 64);
        sscanf(e->p.lora, "%299s", file);
        for (int i = 0; i < n; i++)
            snprintf(e->lora_files[e->n_loras++], 200, "%s", files[i]);
        int have = !*file;
        for (int i = 0; i < e->n_loras && !have; i++)
            have = !strcmp(e->lora_files[i], file);
        if (!have)
            snprintf(e->lora_files[e->n_loras++], 200, "%.199s", file);
        const char *items[66];
        items[0] = _("None");
        for (int i = 0; i < e->n_loras; i++)
            items[i + 1] = e->lora_files[i];
        e->lora = sx_dropdown_new(win, items, e->n_loras + 1, 0);
        sx_widget_on_change(e->lora, touched, e);
        e->trigger = sx_entry_new(win, "", _("trigger word"));
        sx_entry_live(e->trigger, 1);
        sx_entry_chars(e->trigger, 16);
        sx_widget_on_change(e->trigger, touched, e);
        SxWidget *lline[] = { e->lora, e->trigger };
        form_line(f, _("LoRA"), lline, 2);
    }
    {                               /* its voice: the voice server's profiles, plus its own when it isn't there */
        e->n_voices = voice_profiles(e->voices, 64);
        int have = !*e->p.voice;
        for (int i = 0; i < e->n_voices && !have; i++)
            have = !strcmp(e->voices[i], e->p.voice);
        if (!have)
            snprintf(e->voices[e->n_voices++], 96, "%s", e->p.voice);
        const char *items[66];
        items[0] = _("None");
        for (int i = 0; i < e->n_voices; i++)
            items[i + 1] = e->voices[i];
        e->voice = sx_dropdown_new(win, items, e->n_voices + 1, 0);
        sx_widget_on_change(e->voice, touched, e);
        form_row(f, _("Voice"), e->voice);
    }
    {                               /* this machine's files (as AIcove's persona page) */
        const char *items[] = { _("No access to the files of this machine"),
                                _("May read files (what File access allows)"),
                                _("May read files, and write after asking you each time") };
        e->files = sx_dropdown_new(win, items, 3, 0);
        sx_widget_on_change(e->files, touched, e);
        form_row(f, _("Files"), e->files);
        SxWidget *access = sx_button_new(win, _("File access…"), SX_BUTTON_NORMAL);
        sx_widget_on_change(access, access_open, NULL);
        SxWidget *own = sx_button_new(win, _("Its own folder…"), SX_BUTTON_NORMAL);
        sx_widget_on_change(own, own_open, e);
        SxWidget *line[] = { access, own };
        form_line(f, "", line, 2);
        form_text(f, N_("Reading and writing happen through the chat's file tools. It can never run commands. "
                        "Its own folder: put files for it into \"knowledge\"; it keeps what it should remember "
                        "in \"notes\"."));
    }

    section(e, F_PROMPT, 1);
    form_text(f, N_("Who it is and how it talks."));
    e->prompt = text_field(e);
    form_grow(f, e->prompt, 340);
    form_grow_size(f, e->prompt, height_of("prompt"));

    section(e, F_MEMORY, 1);
    form_text(f, N_("One memory per line."));
    for (int m = 0; m < N_MEMORY; m++) {
        form_wide(f, sx_label_new(win, _(MEMORY_NAMES[m]), SX_LABEL_BOLD));
        e->memory[m] = text_field(e);
        form_grow(f, e->memory[m], 120);
        form_grow_size(f, e->memory[m], height_of(MEMORY_FILES[m]));
    }
    form_on_resize(f, resized, e);

    section(e, F_MACHINES, 0);
    form_text(f, N_("The machines it may reach. Looking runs by itself. Commands only when allowed below, each "
                    "after your yes; root never (it gives you the command)."));
    {                               /* this one, then ~/.ssh/config's Hosts (as Settings → Machines lists them) */
        static SshHost h[MAX_HOSTS - 1];
        int n = remote_ssh_hosts(h, MAX_HOSTS - 1);
        snprintf(e->hosts[e->n_hosts++], 64, "here");
        for (int i = 0; i < n; i++)
            if (strcmp(h[i].name, "here") && !strchr(h[i].name, ','))
                snprintf(e->hosts[e->n_hosts++], 64, "%.63s", h[i].name);
        for (int i = 0; i < e->n_hosts; i++) {
            e->hcheck[i] = sx_check_new(win, i ? e->hosts[i] : _("This machine"), 0);
            sx_widget_on_change(e->hcheck[i], touched, e);
            form_wide(f, e->hcheck[i]);
        }
    }
    {
        const char *items[] = { _("Look only"), _("Look, and commands after your yes") };
        e->mcommands = sx_dropdown_new(win, items, 2, 0);
        sx_widget_on_change(e->mcommands, touched, e);
        form_row(f, _("May"), e->mcommands);
    }
    e->key_make = sx_button_new(win, _("Make its key"), SX_BUTTON_NORMAL);
    sx_widget_on_change(e->key_make, key_make_clicked, e);
    e->key_copy = sx_button_new(win, _("Copy its line"), SX_BUTTON_NORMAL);
    sx_widget_on_change(e->key_copy, key_copy_clicked, e);
    e->key_note = sx_label_new(win, "", SX_LABEL_DIM);
    SxWidget *kline[] = { e->key_make, e->key_copy, e->key_note };
    form_line(f, _("Key"), kline, 3);
    form_text(f, N_("One key for all personas, for the other machines. Its line goes into ~/.ssh/authorized_keys "
                    "there; taken out again, it's shut out."));

    section(e, F_MODEL, 0);
    e->n_models = slynx_models(e->mids, e->mnames, MAX_MODELS);
    if (!e->n_models) {
        form_text(f, N_("No models (Settings → Models)"));
    } else {
        form_text(f, N_("The models it prefers."));
        for (int i = 0; i < e->n_models; i++) {
            e->mcheck[i] = sx_check_new(win, e->mnames[i], 0);
            sx_widget_on_change(e->mcheck[i], touched, e);
            form_wide(f, e->mcheck[i]);
        }
    }

    section(e, F_RATINGS, 0);
    ratings(e);

    section(e, F_SETTINGS, 0);
    form_text(f, N_("Not set: the model decides. One model's settings win over all models'."));
    const char *scopes[MAX_MODELS + 1];
    scopes[0] = _("All models");
    for (int i = 0; i < e->n_models; i++)
        scopes[i + 1] = e->mnames[i];
    e->scope = sx_dropdown_new(win, scopes, e->n_models + 1, 0);
    sx_widget_on_change(e->scope, scope_changed, e);
    form_row(f, _("For"), e->scope);
    for (int k = 0; k < N_PERSONA_KNOBS; k++) {
        const PersonaKnob *kn = &PERSONA_KNOBS[k];
        if (kn->kind == 2) {
            const char *items[] = { _("Not set"), _("On"), _("Off") };
            e->knob[k] = sx_dropdown_new(win, items, 3, 0);
        } else if (kn->step > 0) {      /* a slider and the exact number */
            SxWidget *slider;
            e->knob[k] = form_knob(f, kn->min, kn->max, kn->step, kn->rest, touched, e, &slider);
            SxWidget *line[] = { slider, e->knob[k], sx_label_new(win, _(kn->hint), SX_LABEL_DIM) };
            form_line(f, _(kn->label), line, 3);
            form_tip(f, kn->tip);
            continue;
        } else {
            e->knob[k] = sx_entry_new(win, "", _("not set"));
            sx_entry_live(e->knob[k], 1);
            sx_entry_chars(e->knob[k], 10);
        }
        sx_widget_on_change(e->knob[k], touched, e);
        SxWidget *line[] = { e->knob[k], sx_label_new(win, _(kn->hint), SX_LABEL_DIM) };
        form_line(f, _(kn->label), line, 2);
        form_tip(f, kn->tip);
    }
    form_column(f, 0);
}

void editor_open(const char *id, void (*saved)(const char *old_id, const char *id))
{
    Editor *e = find(id);
    if (e) {
        sys_dialog_raise(e->d);
        return;
    }
    e = calloc(1, sizeof *e);
    if (!e)
        return;
    snprintf(e->id, sizeof e->id, "%s", id);
    if (!persona_load(id, &e->p)) {
        free(e);
        return;
    }
    e->saved = saved;
    /* as big as slynxsys opens: 70 % of the screen's width, 60 % of its height */
    SxApp *app = sys_app();
    int k = sx_px(app, 1000);
    int ww = DisplayWidth(app->dpy, app->screen) * 70 / 100 * 1000 / k;
    int wh = DisplayHeight(app->dpy, app->screen) * 60 / 100 * 1000 / k;
    e->d = sys_dialog_new(N_("Persona"), NULL, ww > 900 ? ww : 900, wh > 520 ? wh : 520, gone, e);
    if (!e->d) {
        persona_free(&e->p);
        free(e);
        return;
    }
    e->next = EDITORS;
    EDITORS = e;
    e->f = sys_dialog_form(e->d);
    e->win = form_window(e->f);
    e->win->on_close = on_close;
    e->win->on_key = on_key;
    build(e);
    e->revert = sys_dialog_button(e->d, N_("Revert"), SX_BUTTON_NORMAL, revert_clicked);
    e->save = sys_dialog_button(e->d, N_("Save"), SX_BUTTON_ACCENT, save_clicked);
    fill(e);
    key_show(e);
    sys_dialog_ready(e->d);
}
