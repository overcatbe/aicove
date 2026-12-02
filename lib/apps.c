/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The installed programs, for every slynx program that needs them (slynxnav, slynxcontrol,
 * slynxsys, millerSX): read from their .desktop files (the freedesktop Desktop Entry spec) by hand,
 * no GLib; sorted into the freedesktop menu's main categories, plus AI.
 *
 *   sx_programs_load / _free         every one that should be shown (the rules GIO uses)
 *   sx_program_read                  one .desktop file, shown or not (a launcher on the desktop)
 *   sx_program_argv / sx_program_run its Exec line, with a file for %f %F %u %U; run in its Path,
 *                                    in your $TERMINAL when it says Terminal=true
 *   sx_mime_type                     what kind a file is (shared-mime-info's globs, else `file`)
 *   sx_programs_for / sx_default_program   who opens that kind (MimeType=), and your default
 *                                    (mimeapps.list, shared with millerX, Thunar, the file dialogs) */
#define _GNU_SOURCE
#include "slynx.h"
#include <fnmatch.h>
#include <signal.h>
#include <ctype.h>
#include <dirent.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* menu order; must match the indexes in MAP below */
const char *SX_CATEGORIES[] = {
    N_("AI"), N_("Accessories"), N_("Development"), N_("Education"), N_("Games"), N_("Graphics"), N_("Internet"),
    N_("Multimedia"), N_("Office"), N_("Science"), N_("Settings"), N_("System"), N_("Other"),
};
const int SX_N_CATEGORIES = sizeof SX_CATEGORIES / sizeof SX_CATEGORIES[0];

/* freedesktop category -> ours. Checked in this order, not the file's: "Settings;System;" belongs
 * under Settings, and a game that also says "Utility" stays a game. */
static const struct { const char *fd; int cat; } MAP[] = {
    { "ArtificialIntelligence", 0 }, { "Settings", 10 }, { "System", 11 }, { "Game", 4 }, { "AudioVideo", 7 },
    { "Audio", 7 }, { "Video", 7 }, { "Development", 2 }, { "Education", 3 }, { "Graphics", 5 }, { "Network", 6 },
    { "Office", 8 }, { "Science", 9 }, { "Utility", 1 },
};

static int category_of(const char *cats)
{
    if (!cats)
        return SX_N_CATEGORIES - 1;
    for (size_t m = 0; m < sizeof MAP / sizeof MAP[0]; m++) {
        size_t n = strlen(MAP[m].fd);
        for (const char *p = cats; (p = strstr(p, MAP[m].fd)); p += n)
            if ((p == cats || p[-1] == ';') && (p[n] == ';' || !p[n]))
                return MAP[m].cat;
    }
    return SX_N_CATEGORIES - 1;
}

/* \s \n \t \r \\ in values */
static char *unescape(const char *v)
{
    char *out = malloc(strlen(v) + 1), *o = out;
    for (; *v; v++) {
        if (*v == '\\' && v[1]) {
            v++;
            *o++ = *v == 's' ? ' ' : *v == 'n' ? '\n' : *v == 't' ? '\t' : *v == 'r' ? '\r' : *v;
        } else {
            *o++ = *v;
        }
    }
    *o = 0;
    return out;
}

static int in_list(const char *list, const char *word)
{
    if (!list || !word)
        return 0;
    size_t n = strlen(word);
    for (const char *p = list; (p = strstr(p, word)); p += n)
        if ((p == list || p[-1] == ';') && (p[n] == ';' || !p[n]))
            return 1;
    return 0;
}

/* the desktop we're on (XDG_CURRENT_DESKTOP may name several, "a:b") listed in an OnlyShowIn? */
static int desktop_in(const char *list)
{
    const char *cur = getenv("XDG_CURRENT_DESKTOP");
    if (!cur || !*cur)
        return 0;
    char buf[256];
    snprintf(buf, sizeof buf, "%s", cur);
    for (char *tok = strtok(buf, ":"); tok; tok = strtok(NULL, ":"))
        if (in_list(list, tok))
            return 1;
    return 0;
}


/* the locale's language, for Name[de_AT], Name[de] */
static void langs(char *full, char *shrt, size_t n)
{
    const char *l = sx_language();          /* the one chosen in slynxsys, else the system's */
    if (!l)
        l = setlocale(LC_MESSAGES, NULL);
    if (!l || !strcmp(l, "C") || !strcmp(l, "POSIX") || !strncmp(l, "C.", 2))
        l = getenv("LANG");
    full[0] = shrt[0] = 0;
    if (!l)
        return;
    snprintf(full, n, "%s", l);
    full[strcspn(full, ".@")] = 0;          /* de_AT.UTF-8 -> de_AT */
    snprintf(shrt, n, "%s", full);
    shrt[strcspn(shrt, "_")] = 0;           /* -> de */
}

static SxProgram *read_entry(const char *file, const char *id, int all)
{
    FILE *f = fopen(file, "r");
    if (!f)
        return NULL;
    char lfull[64], lshort[64];
    langs(lfull, lshort, sizeof lfull);
    char *name = NULL, *name_l1 = NULL, *name_l2 = NULL, *comment = NULL, *exec = NULL, *type = NULL;
    char *cats = NULL, *path = NULL, *tryexec = NULL, *only = NULL, *not = NULL, *icon = NULL, *mimes = NULL;
    int nodisplay = 0, hidden = 0, terminal = 0, in_entry = 0;
    char line[4096];
    while (fgets(line, sizeof line, f)) {
        char *l = sx_trim(line);
        if (*l == '[') {
            in_entry = !strcmp(l, "[Desktop Entry]");
            continue;
        }
        char *eq = strchr(l, '=');
        if (!in_entry || !eq || *l == '#')
            continue;
        *eq = 0;
        char *key = sx_trim(l), *val = sx_trim(eq + 1), **slot = NULL;
        char want1[96], want2[96];
        snprintf(want1, sizeof want1, "Name[%s]", lfull);
        snprintf(want2, sizeof want2, "Name[%s]", lshort);
        if (!strcmp(key, "Name"))
            slot = &name;
        else if (*lfull && !strcmp(key, want1))
            slot = &name_l1;
        else if (*lshort && !strcmp(key, want2))
            slot = &name_l2;
        else if (!strcmp(key, "Comment"))
            slot = &comment;
        else if (!strcmp(key, "Exec"))
            slot = &exec;
        else if (!strcmp(key, "Type"))
            slot = &type;
        else if (!strcmp(key, "Categories"))
            slot = &cats;
        else if (!strcmp(key, "Icon"))
            slot = &icon;
        else if (!strcmp(key, "MimeType"))
            slot = &mimes;
        else if (!strcmp(key, "Path"))
            slot = &path;
        else if (!strcmp(key, "TryExec"))
            slot = &tryexec;
        else if (!strcmp(key, "OnlyShowIn"))
            slot = &only;
        else if (!strcmp(key, "NotShowIn"))
            slot = &not;
        else if (!strcmp(key, "NoDisplay"))
            nodisplay = !strcmp(val, "true");
        else if (!strcmp(key, "Hidden"))
            hidden = !strcmp(val, "true");
        else if (!strcmp(key, "Terminal"))
            terminal = !strcmp(val, "true");
        if (slot && !*slot)
            *slot = unescape(val);
    }
    fclose(f);
    SxProgram *a = NULL;
    /* the same rules GIO uses for "should this be shown" */
    int ok = type && !strcmp(type, "Application") && name && exec &&
             (all || (!nodisplay && !hidden && (!only || desktop_in(only)) && !(not && desktop_in(not)) &&
                      (!tryexec || sx_in_path(tryexec))));
    if (ok) {
        a = calloc(1, sizeof *a);
        a->id = strdup(id);
        a->file = strdup(file);
        a->name = strdup(name_l1 ? name_l1 : name_l2 ? name_l2 : name);
        a->comment = comment ? strdup(comment) : NULL;
        a->exec = strdup(exec);
        a->path = path ? strdup(path) : NULL;
        a->categories = cats ? strdup(cats) : NULL;
        a->icon = icon ? strdup(icon) : NULL;
        a->mimetypes = mimes ? strdup(mimes) : NULL;
        a->terminal = terminal;
        a->cat = category_of(cats);
    }
    free(name), free(name_l1), free(name_l2), free(comment), free(exec), free(type), free(cats);
    free(path), free(tryexec), free(only), free(not), free(icon), free(mimes);
    return a;
}

/* ---- every folder ---- */
typedef struct {
    SxProgram **v;
    int n, cap;
} List;

static int have_id(List *l, const char *id)
{
    for (int i = 0; i < l->n; i++)
        if (!strcmp(l->v[i]->id, id))
            return 1;
    return 0;
}

/* a .desktop file in a subfolder gets the folder in its id: kde/foo.desktop -> kde-foo.desktop */
static void scan(List *l, const char *dir, const char *prefix, List *seen)
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char full[4096], id[1024];
        snprintf(full, sizeof full, "%s/%s", dir, e->d_name);
        snprintf(id, sizeof id, "%s%s", prefix, e->d_name);
        struct stat st;
        if (stat(full, &st))
            continue;
        if (S_ISDIR(st.st_mode)) {
            char pre[1024];
            snprintf(pre, sizeof pre, "%s%s-", prefix, e->d_name);
            scan(l, full, pre, seen);
            continue;
        }
        size_t n = strlen(id);
        if (n < 9 || strcmp(id + n - 8, ".desktop") || have_id(seen, id))
            continue;
        /* the first folder that has an id wins, even if its entry is hidden: that's how you
         * hide a system program, with a copy in ~/.local/share/applications */
        SxProgram *mark = calloc(1, sizeof *mark);
        mark->id = strdup(id);
        if (seen->n == seen->cap) {
            seen->cap = seen->cap ? 2 * seen->cap : 256;
            seen->v = realloc(seen->v, seen->cap * sizeof *seen->v);
        }
        seen->v[seen->n++] = mark;
        SxProgram *a = read_entry(full, id, 0);
        if (!a)
            continue;
        if (l->n == l->cap) {
            l->cap = l->cap ? 2 * l->cap : 256;
            l->v = realloc(l->v, l->cap * sizeof *l->v);
        }
        l->v[l->n++] = a;
    }
    closedir(d);
}

static int by_cat_name(const void *x, const void *y)
{
    const SxProgram *a = *(SxProgram *const *) x, *b = *(SxProgram *const *) y;
    if (a->cat != b->cat)
        return a->cat - b->cat;
    return strcoll(a->name, b->name);
}

SxProgram **sx_programs_load(int *n)
{
    List l = { 0 }, seen = { 0 };
    char dir[4096];
    const char *home = getenv("HOME"), *dh = getenv("XDG_DATA_HOME"), *dd = getenv("XDG_DATA_DIRS");
    if (dh && *dh)
        snprintf(dir, sizeof dir, "%s/applications", dh);
    else
        snprintf(dir, sizeof dir, "%s/.local/share/applications", home ? home : "");
    scan(&l, dir, "", &seen);
    char dirs[4096];
    snprintf(dirs, sizeof dirs, "%s", dd && *dd ? dd : "/usr/local/share:/usr/share");
    char *save = NULL;
    for (char *d = strtok_r(dirs, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
        snprintf(dir, sizeof dir, "%s/applications", d);
        scan(&l, dir, "", &seen);
    }
    for (int i = 0; i < seen.n; i++) {
        free(seen.v[i]->id);
        free(seen.v[i]);
    }
    free(seen.v);
    if (l.n > 1)
        qsort(l.v, l.n, sizeof *l.v, by_cat_name);
    *n = l.n;
    return l.v;
}

void sx_program_free(SxProgram *a)
{
    if (!a)
        return;
    free(a->id), free(a->file), free(a->name), free(a->comment), free(a->exec), free(a->path), free(a->icon);
    free(a->categories), free(a->mimetypes);
    free(a);
}

void sx_programs_free(SxProgram **apps, int n)
{
    for (int i = 0; i < n; i++) {
        SxProgram *a = apps[i];
        sx_program_free(a);
    }
    free(apps);
}

void sx_strv_free(char **v)
{
    for (int i = 0; v && v[i]; i++)
        free(v[i]);
    free(v);
}

/* The Exec line, split like a shell would (quotes, backslashes), with the spec's field codes:
 * %f %F %u %U the file (when there is one; a URI code gets file://…), %c the name, %k the .desktop
 * file, %% a percent sign, %i and the old ones dropped. A file and no code for it: added at the end. */
/* an Electron program (Signal, VS Code, Discord …): its real binary has resources/app.asar beside it.
 * Electron doesn't know slynx as a desktop and keeps its secrets nowhere then; told to use the Secret
 * Service, it finds slynx-keyring (Signal). Chrome and Chromium have no app.asar:
 * they stay as they are. */
static int electron(const char *prog)
{
    char path[4096], real[4096];
    if (!(prog[0] == '/' ? snprintf(path, sizeof path, "%s", prog) > 0 : sx_which(prog, path, sizeof path)))
        return 0;
    if (!realpath(path, real))
        return 0;
    char *slash = strrchr(real, '/');
    if (!slash)
        return 0;
    snprintf(slash, sizeof real - (size_t) (slash - real), "/resources/app.asar");
    return access(real, F_OK) == 0;
}

/* a and b onto buf[*len], only if all of it fits (else 0 and nothing changes) */
static int put(char *buf, size_t *len, size_t cap, const char *a, const char *b)
{
    size_t la = strlen(a), lb = b ? strlen(b) : 0;
    if (*len + la + lb >= cap)
        return 0;
    memcpy(buf + *len, a, la);
    if (lb)
        memcpy(buf + *len + la, b, lb);
    *len += la + lb;
    return 1;
}

/* Exec as arguments. One that doesn't fit whole (a very long Name, path or word) gives an empty
 * list: nothing starts, rather than a cut path opening another file (security review: the old
 * snprintf sum ran past the buffer) */
char **sx_program_argv(const SxProgram *a, const char *file)
{
    int cap = 16, n = 0, used = 0, toolong = 0;
    char **v = calloc(cap, sizeof *v);
    const char *p = a->exec;
    while (*p && !toolong) {
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p)
            break;
        char buf[8192];
        size_t len = 0;
        int quoted = 0, code_only = 0;
        while (*p && (quoted || (*p != ' ' && *p != '\t'))) {
            if (len >= sizeof buf - 2) {
                toolong = 1;
                break;
            }
            if (*p == '"') {
                quoted = !quoted;
                p++;
            } else if (quoted && *p == '\\' && p[1]) {
                buf[len++] = p[1];
                p += 2;
            } else if (*p == '%' && p[1]) {
                char c = p[1];
                p += 2;
                if (c == '%')
                    buf[len++] = '%';
                else if (c == 'c')
                    toolong |= !put(buf, &len, sizeof buf, a->name ? a->name : "", NULL);
                else if (c == 'k')
                    toolong |= !put(buf, &len, sizeof buf, a->file ? a->file : "", NULL);
                else if (file && (c == 'f' || c == 'F')) {
                    toolong |= !put(buf, &len, sizeof buf, file, NULL);
                    used = 1;
                } else if (file && (c == 'u' || c == 'U')) {
                    toolong |= !put(buf, &len, sizeof buf, "file://", file);
                    used = 1;
                } else
                    code_only = 1;      /* no file, %i and old ones: nothing */
            } else {
                buf[len++] = *p++;
            }
        }
        if (toolong)
            break;
        buf[len] = 0;
        if (len == 0 && code_only)
            continue;
        if (n + 2 >= cap) {
            cap *= 2;
            v = realloc(v, cap * sizeof *v);
        }
        v[n++] = strdup(buf);
    }
    if (file && !used && n) {
        if (n + 2 >= cap)
            v = realloc(v, (cap += 2) * sizeof *v);
        v[n++] = strdup(file);
    }
    v[n] = NULL;
    if (toolong) {
        fprintf(stderr, "slynx: %s: a word of its command is too long, not started\n", a->name ? a->name : "?");
        sx_strv_free(v);
        return calloc(1, sizeof(char *));
    }
    if (n && electron(v[0])) {          /* its secrets into the keyring, unless it was told already */
        int told = 0;
        for (int i = 1; i < n; i++)
            told |= !strncmp(v[i], "--password-store", 16);
        if (!told) {
            v = realloc(v, (size_t) (n + 2) * sizeof *v);
            memmove(&v[2], &v[1], (size_t) n * sizeof *v);     /* right after the program, NULL too */
            v[1] = strdup("--password-store=gnome-libsecret");
        }
    }
    return v;
}

/* ---- one file; running one ---- */
SxProgram *sx_program_read(const char *file)
{
    const char *base = strrchr(file, '/');
    return read_entry(file, base ? base + 1 : file, 1);
}


/* its Exec (with file, or NULL), in its Path (else your home), in your $TERMINAL if it asks */
void sx_program_run(const SxProgram *a, const char *file)
{
    char **argv = sx_program_argv(a, file);
    if (!argv[0]) {
        sx_strv_free(argv);
        return;
    }
    if (a->terminal)
        sx_spawn_terminal(argv, a->path);
    else
        sx_spawn(argv, a->path);
    sx_strv_free(argv);
}

/* several files: a program that takes a list (%F, %U) gets them all at once, one that takes one
 * (%f, %u) is started for each (the desktop entry spec's rule) */
void sx_program_run_many(const SxProgram *a, char *const *files, int n)
{
    if (n <= 1) {
        sx_program_run(a, n ? files[0] : NULL);
        return;
    }
    int list = strstr(a->exec, "%F") || strstr(a->exec, "%U"), uri = strstr(a->exec, "%U") != NULL;
    if (!list) {
        for (int i = 0; i < n; i++)
            sx_program_run(a, files[i]);
        return;
    }
    char **one = sx_program_argv(a, files[0]), first[4200];
    snprintf(first, sizeof first, "%s%s", uri ? "file://" : "", files[0]);
    int k = 0;
    while (one[k])
        k++;
    char **v = calloc((size_t) (k + n + 1), sizeof *v);
    int m = 0, rest = 0;
    for (int i = 0; i < k; i++) {
        v[m++] = strdup(one[i]);
        if (!rest && !strcmp(one[i], first) && (rest = 1))  /* the rest right after the first, once
                                                             * (%F twice wrote past v) */
            for (int f = 1; f < n; f++) {
                char b[4200];
                snprintf(b, sizeof b, "%s%s", uri ? "file://" : "", files[f]);
                v[m++] = strdup(b);
            }
    }
    v[m] = NULL;
    sx_strv_free(one);
    if (a->terminal)
        sx_spawn_terminal(v, a->path);
    else
        sx_spawn(v, a->path);
    sx_strv_free(v);
}

/* ---- kinds of files, and who opens them ---- */
/* shared-mime-info's file-name patterns, read once (a column of 500 files asks 500 times) */
typedef struct {
    char *mime, *pat;
} Glob;
static Glob *GLOBS;
static int NGLOBS = -1;

static void read_globs(void)
{
    NGLOBS = 0;
    const char *dd = getenv("XDG_DATA_DIRS");
    char dirs[4096];
    snprintf(dirs, sizeof dirs, "%s", dd && *dd ? dd : "/usr/local/share:/usr/share");
    char *save = NULL;
    for (char *d = strtok_r(dirs, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
        char f[4200];
        snprintf(f, sizeof f, "%s/mime/globs2", d);
        FILE *fp = fopen(f, "r");
        if (!fp)
            continue;
        char line[512];
        while (fgets(line, sizeof line, fp)) {
            if (line[0] == '#')
                continue;
            line[strcspn(line, "\n")] = 0;
            char *s2 = NULL, *w = strtok_r(line, ":", &s2), *mime = strtok_r(NULL, ":", &s2),
                 *pat = strtok_r(NULL, ":", &s2);
            (void) w;
            if (!mime || !pat)
                continue;
            GLOBS = realloc(GLOBS, sizeof *GLOBS * (size_t) (NGLOBS + 1));
            GLOBS[NGLOBS++] = (Glob) { strdup(mime), strdup(pat) };
        }
        fclose(fp);
    }
}

/* the longest pattern that fits wins (*.tar.gz before *.gz) */
static int by_globs(const char *base, char *out, size_t n)
{
    if (NGLOBS < 0)
        read_globs();
    size_t best = 0;
    for (int i = 0; i < NGLOBS; i++) {
        size_t pl = strlen(GLOBS[i].pat);
        if (pl > best && fnmatch(GLOBS[i].pat, base, FNM_CASEFOLD) == 0) {
            best = pl;
            snprintf(out, n, "%s", GLOBS[i].mime);
        }
    }
    return best > 0;
}

/* by name only, no look inside (fast, for lists): "" when the name says nothing */
void sx_mime_by_name(const char *path, char *out, size_t n)
{
    const char *base = strrchr(path, '/');
    *out = 0;
    by_globs(base ? base + 1 : path, out, n);
}

/* ---- Recognise files by content (millerX 0.8.6, SCerovec's idea), off unless a program switches
 * it on: the file asked about is also read by `file` (only the one selected or opened; lists stay
 * by name). Where its content is of another *family* than its name says (a "holiday.jpg" that is a
 * program, text or an archive; a "notes.txt" that is a picture), the content wins. Inside a family
 * the name stays: guesses between text kinds are weak, office files are zips inside. Not a virus
 * scanner. ---- */
static int BY_CONTENT;

void sx_mime_content(int on)
{
    BY_CONTENT = on;
}

enum { F_OTHER, F_EXEC, F_TEXT, F_MEDIA, F_DOC, F_ARCHIVE };

static int starts(const char *s, const char *p)
{
    return !strncmp(s, p, strlen(p));
}

static int family(const char *m)
{
    static const char *const EXE[] = { "application/x-executable", "application/x-sharedlib",
        "application/x-pie-executable", "application/x-dosexec", "application/x-ms-dos-executable",
        "application/vnd.microsoft.portable-executable", NULL };
    static const char *const ARC[] = { "application/zip", "application/x-tar", "application/gzip",
        "application/x-gzip", "application/x-xz", "application/x-bzip2", "application/zstd",
        "application/x-zstd", "application/x-7z-compressed", "application/x-rar", "application/vnd.rar",
        "application/x-compressed-tar", "application/x-lzma", "application/x-lzip", NULL };
    for (int i = 0; EXE[i]; i++)
        if (!strcmp(m, EXE[i]))
            return F_EXEC;
    if (!strcmp(m, "image/x-xbitmap") || !strcmp(m, "image/x-xpixmap") || starts(m, "image/x-portable-"))
        return F_TEXT;                  /* pictures that are text inside */
    if (starts(m, "text/"))
        return F_TEXT;
    if (starts(m, "image/") || starts(m, "audio/") || starts(m, "video/"))
        return F_MEDIA;
    if (!strcmp(m, "application/pdf") || !strcmp(m, "application/postscript") || !strcmp(m, "application/msword") ||
        !strcmp(m, "application/rtf") || !strcmp(m, "application/epub+zip") ||
        starts(m, "application/vnd.oasis.opendocument") || starts(m, "application/vnd.openxmlformats") ||
        starts(m, "application/vnd.ms-"))
        return F_DOC;
    for (int i = 0; ARC[i]; i++)
        if (!strcmp(m, ARC[i]))
            return F_ARCHIVE;
    return F_OTHER;
}

static void by_file(const char *path, char *out, size_t n)
{
    char *said = NULL;                  /* by its content: file --mime-type, no shell */
    *out = 0;
    if (sx_run((char *const[]) { "file", "--mime-type", "-b", "-L", "--", (char *) path, NULL }, NULL, NULL, 0, &said) == 0)
        snprintf(out, n, "%.*s", (int) strcspn(said, "\n"), said);
    sx_run_free(said);
}

void sx_mime_type(const char *path, char *out, size_t n)
{
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    *out = 0;
    if (!by_globs(base, out, n)) {
        by_file(path, out, n);
        return;
    }
    if (!BY_CONTENT)
        return;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size == 0)
        return;
    char c[128];
    by_file(path, c, sizeof c);
    if (!*c || !strcmp(c, "application/octet-stream") || !strcmp(c, out))
        return;
    int nf = family(out), cf = family(c);
    int flip = cf != nf && (cf == F_EXEC                    /* a program is always shown as one */
                            || ((nf == F_MEDIA || nf == F_DOC || nf == F_ARCHIVE || nf == F_TEXT) && cf != F_OTHER &&
                                !(nf == F_DOC && cf == F_ARCHIVE)));
    if (flip)
        snprintf(out, n, "%s", c);
}

/* the programs that open mime (text: also those for text/plain); pointers into all */
int sx_programs_for(SxProgram **all, int n, const char *mime, SxProgram ***out)
{
    int k = 0;
    *out = NULL;
    for (int i = 0; i < n; i++) {
        int ok = in_list(all[i]->mimetypes, mime);
        if (!ok && !strncmp(mime, "text/", 5))
            ok = in_list(all[i]->mimetypes, "text/plain");
        if (ok) {
            *out = realloc(*out, sizeof **out * (size_t) (k + 1));
            (*out)[k++] = all[i];
        }
    }
    return k;
}

/* the value of mime in a file's [Default Applications] (the first id), "" if it has none */
static void default_in(const char *file, const char *mime, char *out, size_t n)
{
    *out = 0;
    FILE *f = fopen(file, "r");
    if (!f)
        return;
    char line[4096], group[64] = "";
    size_t ml = strlen(mime);
    while (fgets(line, sizeof line, f) && !*out) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '[') {
            snprintf(group, sizeof group, "%s", line);
            continue;
        }
        if (!strcmp(group, "[Default Applications]") && !strncmp(line, mime, ml) && line[ml] == '=') {
            char *v = line + ml + 1;
            v[strcspn(v, ";")] = 0;
            snprintf(out, n, "%s", v);
        }
    }
    fclose(f);
}

/* the files that say who opens what, first one wins (freedesktop's mime-apps spec): in your config,
 * then the system's config folders, then the data folders; in each, this desktop's own list
 * (slynx-mimeapps.list: slynx's defaults, slynxedit for text …) before the shared one. So what you
 * chose (~/.config/mimeapps.list) always wins over slynx's, and slynx's over the system's. */
static int mimeapps_files(char files[][1024], int max)
{
    const char *home = getenv("HOME"), *cd = getenv("XDG_CONFIG_DIRS"), *dd = getenv("XDG_DATA_DIRS");
    char desk[64] = "";
    const char *cur = getenv("XDG_CURRENT_DESKTOP");
    if (cur && *cur) {
        snprintf(desk, sizeof desk, "%.*s", (int) strcspn(cur, ":"), cur);
        for (char *c = desk; *c; c++)
            *c = (char) tolower((unsigned char) *c);
    }
    int k = 0;
    char dirs[16][900];
    int nd = 0;
    char ch[900];
    sx_config_path("", ch, sizeof ch);          /* ~/.config/ */
    if (nd < 16)
        snprintf(dirs[nd++], sizeof dirs[0], "%s", ch);
    char list[2048];
    snprintf(list, sizeof list, "%s", cd && *cd ? cd : "/etc/xdg");
    for (char *t = strtok(list, ":"); t && nd < 16; t = strtok(NULL, ":"))
        snprintf(dirs[nd++], sizeof dirs[0], "%s/", t);
    if (home && nd < 16)
        snprintf(dirs[nd++], sizeof dirs[0], "%s/.local/share/applications/", home);
    snprintf(list, sizeof list, "%s", dd && *dd ? dd : "/usr/local/share:/usr/share");
    for (char *t = strtok(list, ":"); t && nd < 16; t = strtok(NULL, ":"))
        snprintf(dirs[nd++], sizeof dirs[0], "%s/applications/", t);
    for (int i = 0; i < nd && k + 2 <= max; i++) {
        size_t l = strlen(dirs[i]);
        const char *sep = l && dirs[i][l - 1] == '/' ? "" : "/";
        if (*desk)
            snprintf(files[k++], 1024, "%s%s%s-mimeapps.list", dirs[i], sep, desk);
        snprintf(files[k++], 1024, "%s%smimeapps.list", dirs[i], sep);
    }
    return k;
}

/* your default for mime, its desktop id ("" when none) */
void sx_default_program(const char *mime, char *out, size_t n)
{
    *out = 0;
    char files[40][1024];
    int k = mimeapps_files(files, 40);
    for (int i = 0; i < k && !*out; i++)
        default_in(files[i], mime, out, n);
}

/* from now on id opens mime: into ~/.config/mimeapps.list's [Default Applications] (the line
 * replaced, or added; the rest of the file as it was), as millerX's "Set default" does. 0: failed */
int sx_set_default_program(const char *mime, const char *id)
{
    char path[1024], tmp[1100];
    sx_config_path("mimeapps.list", path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *in = fopen(path, "r"), *out = fopen(tmp, "w");
    if (!out) {
        if (in)
            fclose(in);
        return 0;
    }
    char line[4096], group[64] = "";
    size_t ml = strlen(mime);
    int done = 0, had_group = 0;
    while (in && fgets(line, sizeof line, in)) {
        char bare[4096];
        snprintf(bare, sizeof bare, "%s", line);
        bare[strcspn(bare, "\r\n")] = 0;
        if (bare[0] == '[') {
            if (!strcmp(group, "[Default Applications]") && !done) {   /* the group ends: ours goes last */
                fprintf(out, "%s=%s\n", mime, id);
                done = 1;
            }
            snprintf(group, sizeof group, "%s", bare);
            if (!strcmp(group, "[Default Applications]"))
                had_group = 1;
        } else if (!strcmp(group, "[Default Applications]") && !strncmp(bare, mime, ml) && bare[ml] == '=') {
            if (!done)
                fprintf(out, "%s=%s\n", mime, id);
            done = 1;
            continue;
        }
        fputs(line, out);
        if (!strchr(line, '\n'))
            fputc('\n', out);
    }
    if (!done) {
        if (!had_group)
            fprintf(out, "\n[Default Applications]\n");
        fprintf(out, "%s=%s\n", mime, id);
    }
    if (in)
        fclose(in);
    int ok = fclose(out) == 0;
    if (!ok || rename(tmp, path) != 0) {
        unlink(tmp);
        return 0;
    }
    return 1;
}
