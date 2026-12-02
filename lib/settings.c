/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A program's own settings ("it's an app, shouldn't it have its own settings?"):
 * ~/.config/slynx/<program>, one "key = value" a line. The theme keeps only how slynx looks; what
 * a program does lives here, so switching themes never changes it. slynxsys is the one place that
 * sets them (the rule); the program reads them.
 *
 *   sx_setting_get(prog, key)          its value, NULL if not set (the file is read again whenever
 *   sx_setting_bool / sx_setting_int   it changed); on/yes/true/1 … as sx_theme_bool
 *   sx_setting_put(prog, key, value)   slynxsys: a new value, kept until saved or forgotten
 *   sx_settings_save(app, prog)        slynxsys: into the file (replaced in one step), then told:
 *   sx_settings_forget(prog)           slynxsys: Revert, what the file says again
 *
 * Telling: _SLYNX_SETTINGS on the root window holds the program's name; every slynx program hears
 * it (sx_main) and calls app->on_settings(app, prog, data), the program it is for reads again. */
#include "slynx.h"
#include <X11/Xatom.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    char prog[32], key[64], value[256];
} Item;

typedef struct {
    char prog[32];
    time_t mtime;                   /* the file's when read (0: none) */
    int pending;                    /* changed by sx_setting_put, not saved yet: don't read over it */
} Read;

static Item *ITEMS;
static int N_ITEMS;
static Read READ[16];
static int N_READ;

static void path_of(const char *prog, char *out, size_t n)
{
    char rel[64];
    snprintf(rel, sizeof rel, "slynx/%s", prog);
    sx_config_path(rel, out, n);
}

static void drop(const char *prog)
{
    int k = 0;
    for (int i = 0; i < N_ITEMS; i++)
        if (strcmp(ITEMS[i].prog, prog))
            ITEMS[k++] = ITEMS[i];
    N_ITEMS = k;
}

static Item *find(const char *prog, const char *key)
{
    for (int i = 0; i < N_ITEMS; i++)
        if (!strcmp(ITEMS[i].prog, prog) && !strcmp(ITEMS[i].key, key))
            return &ITEMS[i];
    return NULL;
}

static void put(const char *prog, const char *key, const char *value)
{
    Item *it = find(prog, key);
    if (!it) {
        ITEMS = realloc(ITEMS, sizeof *ITEMS * (size_t) (N_ITEMS + 1));
        it = &ITEMS[N_ITEMS++];
        snprintf(it->prog, sizeof it->prog, "%s", prog);
        snprintf(it->key, sizeof it->key, "%s", key);
    }
    snprintf(it->value, sizeof it->value, "%s", value);
}

static Read *read_of(const char *prog)
{
    for (int i = 0; i < N_READ; i++)
        if (!strcmp(READ[i].prog, prog))
            return &READ[i];
    if (N_READ == (int) (sizeof READ / sizeof READ[0]))
        return &READ[0];
    Read *r = &READ[N_READ++];
    memset(r, 0, sizeof *r);
    snprintf(r->prog, sizeof r->prog, "%s", prog);
    r->mtime = -1;
    return r;
}

/* the file again if it changed since (and nothing waits to be saved) */
static void fresh(const char *prog)
{
    Read *r = read_of(prog);
    if (r->pending)
        return;
    char p[1024];
    path_of(prog, p, sizeof p);
    struct stat st;
    time_t mt = stat(p, &st) == 0 ? st.st_mtime : 0;
    if (mt == r->mtime)
        return;
    r->mtime = mt;
    drop(prog);
    FILE *f = fopen(p, "r");
    if (!f)
        return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *s = line;
        while (*s == ' ' || *s == '\t')
            s++;
        if (*s == '#' || !*s || *s == '\n')
            continue;
        char *eq = strchr(s, '=');
        if (!eq)
            continue;
        *eq = 0;
        char *k = s, *v = eq + 1, *e;
        for (e = k + strlen(k); e > k && (e[-1] == ' ' || e[-1] == '\t'); e--)
            e[-1] = 0;
        while (*v == ' ' || *v == '\t')
            v++;
        v[strcspn(v, "\r\n")] = 0;
        for (e = v + strlen(v); e > v && (e[-1] == ' ' || e[-1] == '\t'); e--)
            e[-1] = 0;
        put(prog, k, v);
    }
    fclose(f);
}

const char *sx_setting_get(const char *prog, const char *key)
{
    fresh(prog);
    Item *it = find(prog, key);
    return it ? it->value : NULL;
}

int sx_setting_bool(const char *prog, const char *key, int dflt)
{
    const char *v = sx_setting_get(prog, key);
    if (!v)
        return dflt;
    if (!strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true") || !strcmp(v, "1"))
        return 1;
    if (!strcasecmp(v, "off") || !strcasecmp(v, "no") || !strcasecmp(v, "false") || !strcmp(v, "0"))
        return 0;
    return dflt;
}

int sx_setting_int(const char *prog, const char *key, int dflt, int min, int max)
{
    const char *v = sx_setting_get(prog, key);
    if (!v || !*v)
        return dflt;
    char *end;
    long n = strtol(v, &end, 10);
    return *end || n < min || n > max ? dflt : (int) n;
}

void sx_setting_put(const char *prog, const char *key, const char *value)
{
    fresh(prog);
    read_of(prog)->pending = 1;
    put(prog, key, value ? value : "");
}

void sx_settings_forget(const char *prog)
{
    Read *r = read_of(prog);
    r->pending = 0;
    r->mtime = -1;                  /* read again at the next get */
}

static Atom settings_atom(SxApp *app)
{
    static Atom a;
    if (!a)
        a = XInternAtom(app->dpy, "_SLYNX_SETTINGS", False);
    return a;
}

int sx_settings_save(SxApp *app, const char *prog)
{
    char p[1024], tmp[1100];
    path_of(prog, p, sizeof p);
    sx_mkdirs_for(p, 0755);
    snprintf(tmp, sizeof tmp, "%s.new", p);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return 0;
#ifdef AICOVE_STANDALONE
    fprintf(f, "# AIcove's settings: %s (Settings writes this)\n", prog);
#else
    fprintf(f, "# %s's own settings (slynxsys writes this; how slynx looks is in theme)\n", prog);
#endif
    for (int i = 0; i < N_ITEMS; i++)
        if (!strcmp(ITEMS[i].prog, prog))
            fprintf(f, "%s = %s\n", ITEMS[i].key, ITEMS[i].value);
    int ok = fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok = fclose(f) == 0 && ok;
    if (!ok || rename(tmp, p) != 0) {
        unlink(tmp);
        return 0;
    }
    Read *r = read_of(prog);
    r->pending = 0;
    r->mtime = -1;
    if (app) {                          /* every slynx program hears whose settings changed */
        XChangeProperty(app->dpy, app->root, settings_atom(app), XA_STRING, 8, PropModeReplace,
                        (const unsigned char *) prog, (int) strlen(prog));
        XFlush(app->dpy);
    }
    return 1;
}

/* sx_main: a program's settings were saved; its name into prog (n bytes), 1 if it was that */
int sx_settings_event(SxApp *app, const XEvent *ev, char *prog, size_t n)
{
    if (ev->type != PropertyNotify || ev->xproperty.window != app->root ||
        ev->xproperty.atom != settings_atom(app) || ev->xproperty.state != PropertyNewValue)
        return 0;
    Atom type;
    int format;
    unsigned long len, after;
    unsigned char *data = NULL;
    *prog = 0;
    if (XGetWindowProperty(app->dpy, app->root, settings_atom(app), 0, 16, False, XA_STRING, &type, &format,
                           &len, &after, &data) == Success && data) {
        snprintf(prog, n, "%.*s", (int) len, (const char *) data);
        XFree(data);
    }
    sx_settings_forget(prog);           /* read again at the next get */
    return 1;
}
