/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Controls bound to theme variables, for every slynxsys page that sets something in the theme.
 *
 * A bound control shows the variable's value, sets it live when you change it (slynxsys itself
 * changes at once), marks the page as changed (Apply / Revert), and shows the theme again after
 * Revert. A page is then little more than a list:
 *
 *   form_theme_color(f, "Accent", "accent");
 *   form_theme_number(f, "Corners", "radius", 0, 8, "px");
 *
 * with .load = form_theme_load and .apply = form_theme_apply. The parts are libslynx's: colour
 * field, font chooser, number field with ▲▼, radio buttons, check box.
 *
 * A program's own settings (not the theme: what it does, not how it looks) bind the same way with
 * form_setting_*: they read and write ~/.config/slynx/<program> (libslynx settings.c), shown at once
 * in slynxsys, taken over by the program at Apply. One page may have both (slynxterm). */
#include "../aicove/chooser.h"
#include "sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

enum { B_COLOR, B_NUMBER, B_CHOICE, B_CHECK, B_FONT, B_SLIDER, B_TEXT, B_DROPDOWN };
#define MAX_BINDS 64
#define MAX_CHOICES 8

typedef struct {
    int kind;
    char var[64];
    SysForm *form;
    SxColorField *cf;
    SxFontChooser *fc;
    SxWidget *entry, *check, *hint, *slider, *dropdown;
    SxWidget *radio[MAX_CHOICES];
    const char *const *values;
    int n, min, max;
    char prog[32];                  /* a program's own setting ("miller"); "": the theme */
    char dflt[64];                  /* its value when the file doesn't say */
} Bind;

/* one page is open at a time: its bindings */
static Bind BINDS[MAX_BINDS];
static int N_BINDS;
static SysForm *FORM;
static SxSuggest *FAMILIES;         /* the font families, shared by the page's font choosers */
static int GROUP = 100;             /* radio groups of their own */
static void (*ON_SET)(SysForm *f, const char *var);   /* the page's own, after a set */

static Bind *new_bind(SysForm *f, int kind, const char *var)
{
    if (FORM != f) {                /* a new page: the old one's bindings are gone */
        form_theme_free(FORM);
        FORM = f;
    }
    if (N_BINDS == MAX_BINDS)
        return NULL;
    Bind *b = &BINDS[N_BINDS++];
    memset(b, 0, sizeof *b);
    b->kind = kind;
    b->form = f;
    snprintf(b->var, sizeof b->var, "%s", var);
    return b;
}

static SxApp *app_of(Bind *b)
{
    return form_window(b->form)->app;
}

/* the value a control shows: the program's file (or its default), else the theme */
static const char *value_of(Bind *b)
{
    if (!*b->prog)
        return sx_theme_get(b->var);
    const char *v = sx_setting_get(b->prog, b->var);
    return v ? v : b->dflt;
}

/* a variable changed: into the theme (live), samples drawn again, the page has changes */
static void set(Bind *b, const char *value)
{
    if (*b->prog) {                         /* a program's own: kept for Apply */
        sx_setting_put(b->prog, b->var, value);
        if (ON_SET)
            ON_SET(b->form, b->var);
        form_changed(b->form);
        return;
    }
    sx_theme_set(app_of(b), b->var, value);
    for (int i = 0; i < N_BINDS; i++) {
        Bind *o = &BINDS[i];
        if (o->kind == B_FONT)              /* fonts look different when the drawing settings change */
            sx_font_chooser_refresh(o->fc);
        const char *raw = sx_theme_get_raw(o->var);
        if (o != b && o->kind == B_COLOR && raw && raw[0] == '$')
            sx_color_field_set(o->cf, sx_theme_get(o->var));   /* "from $accent": follows it */
    }
    if (ON_SET)
        ON_SET(b->form, b->var);
    form_changed(b->form);
}

/* "from $yellow" when the file names another variable */
static void show_hint(Bind *b)
{
    if (!b->hint)
        return;
    const char *raw = sx_theme_get_raw(b->var);
    char t[96] = "";
    if (raw && raw[0] == '$')
        snprintf(t, sizeof t, _("from %s"), raw);
    sx_label_set(b->hint, t);
}

/* ---- colour ---- */
static void on_color(SxColorField *cf, void *data)
{
    Bind *b = data;
    set(b, sx_color_field_get(cf));
    if (b->hint)
        sx_label_set(b->hint, "");          /* it's a colour of its own now */
}

/* a colour bound to the theme, its field and box only (for a grid of colours, form_per_line);
 * the two into out, how many */
int form_theme_color_parts(SysForm *f, const char *var, SxWidget *out[2])
{
    Bind *b = new_bind(f, B_COLOR, var);
    if (!b)
        return 0;
    b->cf = sx_color_field_new(form_window(f), on_color, b);
    SxWidget **w;
    int n = sx_color_field_widgets(b->cf, &w);
    out[0] = w[0];
    out[1] = n > 1 ? w[1] : NULL;
    return n > 1 ? 2 : 1;
}

void form_theme_color(SysForm *f, const char *label, const char *var)
{
    Bind *b = new_bind(f, B_COLOR, var);
    if (!b)
        return;
    SxWindow *win = form_window(f);
    b->cf = sx_color_field_new(win, on_color, b);
    b->hint = sx_label_new(win, "", SX_LABEL_DIM);
    SxWidget **w;
    int n = sx_color_field_widgets(b->cf, &w);
    SxWidget *line[3] = { w[0], n > 1 ? w[1] : NULL, b->hint };
    form_line(f, label, line, 3);
}

/* ---- number ---- */
static void on_number(SxWidget *w, void *data)
{
    Bind *b = data;
    int v = atoi(sx_entry_get(w));
    if (!*sx_entry_get(w) || v < b->min || v > b->max)
        return;                             /* not a number in range yet: wait for more */
    char t[16];
    snprintf(t, sizeof t, "%d", v);
    const char *now = value_of(b);
    if (now && !strcmp(now, t))
        return;
    set(b, t);
}

/* a number box as wide as the biggest number it takes (cache 1024 MB showed as "024"), at least 2 */
static int number_chars(int min, int max)
{
    int digits = 1;
    for (int m = max; m >= 10; m /= 10)
        digits++;
    return (digits < 2 ? 2 : digits) + (min < 0);
}

SxWidget *form_theme_number_field(SysForm *f, const char *var, int min, int max)
{
    Bind *b = new_bind(f, B_NUMBER, var);
    if (!b)
        return NULL;
    b->min = min, b->max = max;
    b->entry = sx_entry_new(form_window(f), "", "");
    sx_entry_chars(b->entry, number_chars(min, max));
    sx_entry_spin(b->entry, min, max);
    sx_entry_live(b->entry, 1);
    sx_widget_on_change(b->entry, on_number, b);
    return b->entry;
}

void form_theme_number(SysForm *f, const char *label, const char *var, int min, int max, const char *unit)
{
    Bind *b = new_bind(f, B_NUMBER, var);
    if (!b)
        return;
    SxWindow *win = form_window(f);
    b->min = min, b->max = max;
    b->entry = sx_entry_new(win, "", "");
    sx_entry_chars(b->entry, number_chars(min, max));
    sx_entry_spin(b->entry, min, max);
    sx_entry_live(b->entry, 1);
    sx_widget_on_change(b->entry, on_number, b);
    SxWidget *line[2] = { b->entry, sx_label_new(win, unit && *unit ? _(unit) : "", SX_LABEL_DIM) };
    form_line(f, label, line, 2);
}

/* ---- a slider: for what is fine to slide through live (opacity, not font sizes) ---- */
static void on_slider(SxWidget *w, void *data)
{
    char t[16];
    snprintf(t, sizeof t, "%d", sx_slider_get(w));
    set(data, t);
}

void form_theme_slider(SysForm *f, const char *label, const char *var, int min, int max, const char *unit)
{
    Bind *b = new_bind(f, B_SLIDER, var);
    if (!b)
        return;
    b->min = min, b->max = max;
    b->slider = sx_slider_new(form_window(f), min, max, max, unit && *unit ? _(unit) : "");
    sx_widget_on_change(b->slider, on_slider, b);
    form_row(f, label, b->slider);
}

/* ---- one of a few ---- */
static void on_choice(SxWidget *w, void *data)
{
    Bind *b = data;
    if (!sx_check_get(w))
        return;
    for (int i = 0; i < b->n; i++)
        if (b->radio[i] == w)
            set(b, b->values[i]);
}

/* the choice's radio buttons only, into out (n of them): for a page that places them itself */
int form_theme_choice_parts(SysForm *f, const char *var, const char *const *values, const char *const *names,
                            int n, SxWidget **out)
{
    Bind *b = new_bind(f, B_CHOICE, var);
    if (!b)
        return 0;
    b->values = values;
    b->n = n < MAX_CHOICES ? n : MAX_CHOICES;
    int group = GROUP++;
    for (int i = 0; i < b->n; i++) {
        out[i] = b->radio[i] = sx_radio_new(form_window(f), _(names[i]), group, i == 0);
        sx_widget_on_change(b->radio[i], on_choice, b);
    }
    return b->n;
}

void form_theme_choice(SysForm *f, const char *label, const char *var, const char *const *values,
                       const char *const *names, int n)
{
    Bind *b = new_bind(f, B_CHOICE, var);
    if (!b)
        return;
    SxWindow *win = form_window(f);
    b->values = values;
    b->n = n < MAX_CHOICES ? n : MAX_CHOICES;
    int group = GROUP++;
    for (int i = 0; i < b->n; i++) {
        b->radio[i] = sx_radio_new(win, _(names[i]), group, i == 0);
        sx_widget_on_change(b->radio[i], on_choice, b);
    }
    form_line(f, label, b->radio, b->n);
}

/* ---- on / off ---- */
static void on_check(SxWidget *w, void *data)
{
    set(data, sx_check_get(w) ? "on" : "off");
}

/* on / off as a switch */
void form_theme_toggle(SysForm *f, const char *text, const char *var)
{
    Bind *b = new_bind(f, B_CHECK, var);
    if (!b)
        return;
    b->check = sx_toggle_new(form_window(f), text && *text ? _(text) : "", 0);
    sx_widget_on_change(b->check, on_check, b);
    form_line_left(f, &b->check, 1);
}

void form_theme_check(SysForm *f, const char *label, const char *text, const char *var)
{
    Bind *b = new_bind(f, B_CHECK, var);
    if (!b)
        return;
    b->check = sx_check_new(form_window(f), text && *text ? _(text) : "", 0);
    sx_widget_on_change(b->check, on_check, b);
    form_row(f, label, b->check);
}

/* ---- one of many: a dropdown (values must stay while the page is open) ---- */
static void on_dropdown(SxWidget *w, void *data)
{
    Bind *b = data;
    int i = sx_dropdown_get(w);
    if (i >= 0 && i < b->n)
        set(b, b->values[i]);
}

void form_theme_dropdown(SysForm *f, const char *label, const char *var, const char *const *values,
                         const char *const *names, int n)
{
    Bind *b = new_bind(f, B_DROPDOWN, var);
    if (!b)
        return;
    b->values = values;
    b->n = n;
    const char *shown[64];             /* translated (gettext's strings stay while the program runs) */
    for (int i = 0; i < n && i < 64; i++)
        shown[i] = _(names[i]);
    b->dropdown = sx_dropdown_new(form_window(f), shown, n < 64 ? n : 64, 0);
    sx_widget_on_change(b->dropdown, on_dropdown, b);
    form_row(f, label, b->dropdown);
}

/* ---- words (a name) ---- */
static void on_text(SxWidget *w, void *data)
{
    set(data, sx_entry_get(w));
}

SxWidget *form_theme_text_field(SysForm *f, const char *var, const char *placeholder)
{
    Bind *b = new_bind(f, B_TEXT, var);
    if (!b)
        return NULL;
    b->entry = sx_entry_new(form_window(f), "", placeholder && *placeholder ? _(placeholder) : placeholder);
    sx_entry_live(b->entry, 1);
    sx_widget_on_change(b->entry, on_text, b);
    return b->entry;
}

void form_theme_text(SysForm *f, const char *label, const char *var, const char *placeholder)
{
    Bind *b = new_bind(f, B_TEXT, var);
    if (!b)
        return;
    b->entry = sx_entry_new(form_window(f), "", placeholder && *placeholder ? _(placeholder) : placeholder);
    sx_entry_live(b->entry, 1);
    sx_widget_on_change(b->entry, on_text, b);
    form_row(f, label, b->entry);
}

/* ---- a font ---- */
static void on_font(SxFontChooser *fc, void *data)
{
    set(data, sx_font_chooser_get(fc));
}

void form_theme_font(SysForm *f, const char *label, const char *var)
{
    Bind *b = new_bind(f, B_FONT, var);
    if (!b)
        return;
    SxWindow *win = form_window(f);
    if (!FAMILIES)
        FAMILIES = sx_suggest_fonts(win);
    b->fc = sx_font_chooser_new(win, FAMILIES, on_font, b);
    SxWidget **line, *sample;
    int n = sx_font_chooser_widgets(b->fc, &line, &sample);
    form_line(f, label, line, n);
    form_row(f, NULL, sample);
}

/* ---- the page as a whole ---- */
static int is_on(const char *v)
{
    return v && (!strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true"));
}

void form_theme_load(SysForm *f)
{
    sx_theme_reload(form_window(f)->app);   /* what the file says */
    for (int i = 0; i < N_BINDS; i++)       /* the programs' own too */
        if (BINDS[i].form == f && *BINDS[i].prog)
            sx_settings_forget(BINDS[i].prog);
    form_theme_refresh(f);
}

/* the controls show the theme as it is now (also changes not saved yet) */
void form_theme_refresh(SysForm *f)
{
    for (int i = 0; i < N_BINDS; i++) {
        Bind *b = &BINDS[i];
        if (b->form != f)
            continue;
        const char *v = value_of(b);
        switch (b->kind) {
        case B_COLOR:
            sx_color_field_set(b->cf, v);
            show_hint(b);
            break;
        case B_NUMBER:
        case B_TEXT:
            sx_entry_set(b->entry, v ? v : "");
            break;
        case B_DROPDOWN:
            for (int k = 0; k < b->n; k++)
                if (!strcmp(v ? v : "", b->values[k]))
                    sx_dropdown_set(b->dropdown, k);
            break;
        case B_SLIDER:
            sx_slider_set(b->slider, v ? atoi(v) : b->max);
            break;
        case B_CHOICE:
            for (int k = 0; k < b->n; k++)
                sx_check_set(b->radio[k], v && !strcasecmp(v, b->values[k]));
            break;
        case B_CHECK:
            sx_check_set(b->check, is_on(v));
            break;
        case B_FONT:
            sx_font_chooser_set(b->fc, v);
            break;
        }
    }
    if (FAMILIES)
        sx_suggest_hide(FAMILIES);
}

int form_theme_apply(SysForm *f, char *msg, int len)
{
    SxApp *app = form_window(f)->app;
    int theme = 0, ok = 1;
    char saved[160] = "";
    for (int i = 0; i < N_BINDS; i++) {
        Bind *b = &BINDS[i];
        if (b->form != f)
            continue;
        if (!*b->prog) {
            theme = 1;
            continue;
        }
        int done = 0;                       /* each program's file once */
        for (int k = 0; k < i; k++)
            done |= BINDS[k].form == f && !strcmp(BINDS[k].prog, b->prog);
        if (done)
            continue;
        if (sx_settings_save(app, b->prog))
            snprintf(saved + strlen(saved), sizeof saved - strlen(saved), "%s~/.config/aicove/%s", *saved ? ", " : "", b->prog);
        else
            ok = 0;
    }
    if (theme && !sx_theme_save(app))
        ok = 0;
    if (!ok)
        snprintf(msg, (size_t) len, "%s", _("Couldn't write a settings file."));
    else if (*saved)
        snprintf(msg, (size_t) len, _("Saved in %s%s: the program changes now."), saved, theme ? _(" and the theme") : "");
    else
        snprintf(msg, (size_t) len, "%s", _("Saved."));
    return ok;
}

/* ---- a program's own settings: the theme's controls, bound to its file instead ---- */
static void own(SysForm *f, const char *prog, const char *dflt)
{
    if (FORM != f || !N_BINDS)
        return;
    Bind *b = &BINDS[N_BINDS - 1];          /* the one just made */
    snprintf(b->prog, sizeof b->prog, "%s", prog);
    snprintf(b->dflt, sizeof b->dflt, "%s", dflt ? dflt : "");
}

void form_setting_check(SysForm *f, const char *text, const char *prog, const char *key, int dflt)
{
    form_theme_check(f, NULL, text, key);
    own(f, prog, dflt ? "on" : "off");
}

void form_setting_number(SysForm *f, const char *label, const char *prog, const char *key, int min, int max,
                         const char *unit, int dflt)
{
    char d[16];
    snprintf(d, sizeof d, "%d", dflt);
    form_theme_number(f, label, key, min, max, unit);
    own(f, prog, d);
}

void form_setting_text(SysForm *f, const char *label, const char *prog, const char *key, const char *placeholder,
                       const char *dflt)
{
    form_theme_text(f, label, key, placeholder);
    own(f, prog, dflt);
}

/* the field alone, for a line of your own (a folder and Choose…) */
SxWidget *form_setting_text_field(SysForm *f, const char *prog, const char *key, const char *placeholder,
                                  const char *dflt)
{
    SxWidget *e = form_theme_text_field(f, key, placeholder);
    own(f, prog, dflt);
    return e;
}

/* ---- a folder or a file: its field, and Choose… asking millerSX for one (millersx --choose) ---- */
#define MAX_PATHS 8
static struct {
    SxWidget *field;
    int file;                               /* 1: a file, 0: a folder */
    int choosing;
} PATHS[MAX_PATHS];
static int N_PATHS, PATHS_GEN;              /* the page's; GEN counts pages (an answer for one gone: dropped) */

static void path_chosen(SxApp *a, int code, const char *out, void *data)
{
    (void) a;
    long v = (long) data;
    int i = (int) (v & 0xff);
    if ((int) (v >> 8) != PATHS_GEN || i >= N_PATHS || !PATHS[i].field)
        return;
    PATHS[i].choosing = 0;
    char p[1024] = "";
    if (code == 0 && out)
        snprintf(p, sizeof p, "%.*s", (int) strcspn(out, "\n"), out);
    struct stat st;
    if (!*p || stat(p, &st) != 0 || (PATHS[i].file ? !S_ISREG(st.st_mode) : !S_ISDIR(st.st_mode)))
        return;
    const char *h = getenv("HOME");
    size_t hl = h ? strlen(h) : 0;
    char shown[1100];                       /* ~/… as the setting's own default writes it */
    if (hl > 1 && !strncmp(p, h, hl) && (p[hl] == '/' || !p[hl]))
        snprintf(shown, sizeof shown, "~%s", p + hl);
    else
        snprintf(shown, sizeof shown, "%s", p);
    sx_entry_set(PATHS[i].field, shown);
    sx_widget_changed(PATHS[i].field);      /* as if typed: kept, and Apply knows */
}

static void path_choose(SxWidget *w, void *data)
{
    int i = (int) (long) data;
    if (i >= N_PATHS || PATHS[i].choosing)
        return;
    const char *now = sx_entry_get(PATHS[i].field), *h = getenv("HOME");
    char start[1100];
    if (*now == '~')
        snprintf(start, sizeof start, "%s%s", h ? h : "", now + 1);
    else
        snprintf(start, sizeof start, "%s", now);
    struct stat st;
    if (PATHS[i].file && *start && stat(start, &st) == 0 && S_ISREG(st.st_mode)) {     /* its folder */
        char *slash = strrchr(start, '/');
        if (slash && slash != start)
            *slash = 0;
    }
    if (!*start || stat(start, &st) != 0 || !S_ISDIR(st.st_mode))
        snprintf(start, sizeof start, "%s", h ? h : "/");
    char *argv[] = { (char *) chooser_self(), "--choose", PATHS[i].file ? "file" : "folder", start, NULL };
    if (sx_run_async(w->win->app, argv, NULL, NULL, SX_RUN_QUIET, path_chosen, (void *) (long) (PATHS_GEN << 8 | i)) >= 0)
        PATHS[i].choosing = 1;
}

void form_setting_path(SysForm *f, const char *label, const char *prog, const char *key, const char *placeholder,
                       const char *dflt, int file)
{
    SxWidget *e = form_setting_text_field(f, prog, key, placeholder, dflt);
    SxWidget *choose = sx_button_new(form_window(f), _("Choose…"), SX_BUTTON_NORMAL);
    if (N_PATHS < MAX_PATHS) {
        PATHS[N_PATHS].field = e;
        PATHS[N_PATHS].file = file;
        PATHS[N_PATHS].choosing = 0;
        sx_widget_on_change(choose, path_choose, (void *) (long) N_PATHS);
        N_PATHS++;
    } else {
        sx_widget_disable(choose, 1);
    }
    SxWidget *line[] = { e, choose };
    form_line(f, label, line, 2);
}

void form_setting_choice(SysForm *f, const char *label, const char *prog, const char *key,
                         const char *const *values, const char *const *names, int n, const char *dflt)
{
    form_theme_choice(f, label, key, values, names, n);
    own(f, prog, dflt);
}

void form_theme_on_set(SysForm *f, void (*cb)(SysForm *f, const char *var))
{
    (void) f;
    ON_SET = cb;
}

/* the page closed (its widgets went with the form): what the bindings kept */
void form_theme_free(SysForm *f)
{
    if (!f || f != FORM)
        return;
    for (int i = 0; i < N_BINDS; i++) {
        sx_color_field_free(BINDS[i].cf);
        sx_font_chooser_free(BINDS[i].fc);
    }
    N_BINDS = 0;
    N_PATHS = 0;                            /* a Choose… still open answers into nothing */
    PATHS_GEN = (PATHS_GEN + 1) & 0xffffff;
    ON_SET = NULL;
    sx_suggest_free(FAMILIES);
    FAMILIES = NULL;
    FORM = NULL;
}
