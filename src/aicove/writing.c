/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Writing, as AIcove's writing.py: long texts (a novel, a fic) as projects of chapters, one
 * Markdown file each, in AIcove's folder:
 *   writing/<id>/project.txt          title:, author:, git:, then one "chapter: <file> | <status>" line
 *                                     per chapter, in reading order, and "cast: <file> | V, Jackie Welles"
 *   writing/<id>/chapters/c001.md     the text; its first "# " line is the chapter's title, then one
 *                                     line per paragraph (an empty line is extra space you put there)
 *   writing/<id>/.trash/              deleted chapters
 *   writing/<id>/.git/                with "git: on": a commit when a chapter was worked on
 * The same files as AIcove's: a project folder copied over from there opens here as it is.
 * Import takes pasted text, an HTML file (an AO3 download, a saved page) or a PDF (through
 * pdftotext), turns it into Markdown and splits it into chapters at their headings. */
#define _GNU_SOURCE
#include "writing.h"
#include "persona.h"
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define PROJECT_FILE "project.txt"
static const char IGNORED[] = ".trash/\n*.tmp\nsuggestions/\ntalk/\nreview/\n";
const char *const WR_SPLITS[4] = { N_("Chapter headings"), N_("Markdown headings (# lines)"),
                                   N_("Lines that start with…"), N_("Don't split") };

/* ---- text ---- */
typedef struct {
    char *s;
    size_t len, cap;
} Buf;

static void put(Buf *b, const char *s, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 1024;
        while (b->len + n + 1 > cap)
            cap *= 2;
        char *t = realloc(b->s, cap);
        if (!t)
            return;
        b->s = t;
        b->cap = cap;
    }
    memcpy(b->s + b->len, s, n);
    b->len += n;
    b->s[b->len] = 0;
}

static void puts_(Buf *b, const char *s) { put(b, s, strlen(s)); }

static void putf(Buf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void putf(Buf *b, const char *fmt, ...)
{
    char *t = NULL;
    va_list ap;
    va_start(ap, fmt);
    int n = vasprintf(&t, fmt, ap);
    va_end(ap);
    if (n >= 0)
        put(b, t, (size_t) n);
    free(t);
}

static char *take(Buf *b) { return b->s ? b->s : strdup(""); }

static int is_space(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

/* the character at s (UTF-8): its code, its length */
static unsigned long cp_at(const char *s, int *len)
{
    const unsigned char *u = (const unsigned char *) s;
    if (u[0] < 0x80) {
        *len = u[0] ? 1 : 0;
        return u[0];
    }
    int n = (u[0] & 0xE0) == 0xC0 ? 2 : (u[0] & 0xF0) == 0xE0 ? 3 : (u[0] & 0xF8) == 0xF0 ? 4 : 1;
    unsigned long c = n == 2 ? u[0] & 0x1F : n == 3 ? u[0] & 0x0F : n == 4 ? u[0] & 0x07 : u[0];
    for (int i = 1; i < n; i++) {
        if ((u[i] & 0xC0) != 0x80) {
            *len = 1;
            return 0xFFFD;
        }
        c = c << 6 | (u[i] & 0x3F);
    }
    *len = n;
    return c;
}

/* a word character as Python's \w: letters and digits of any script, _ (punctuation, symbols and
 * spaces of the other scripts' blocks are not) */
static int word_cp(unsigned long c)
{
    if (c < 0x80)
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    if (c <= 0xBF || c == 0xD7 || c == 0xF7)
        return c == 0xAA || c == 0xB2 || c == 0xB3 || c == 0xB5 || c == 0xB9 || c == 0xBA || (c >= 0xBC && c <= 0xBE);
    if ((c >= 0x2000 && c <= 0x206F) || (c >= 0x20A0 && c <= 0x20CF) || (c >= 0x2100 && c <= 0x2BFF) ||
        (c >= 0x3000 && c <= 0x303F) || (c >= 0xFE30 && c <= 0xFE4F) || (c >= 0xFF00 && c <= 0xFF0F) ||
        (c >= 0x1F000 && c <= 0x1FAFF) || c == 0xFFFD)
        return 0;
    return 1;
}

static int word_byte_at(const char *s)
{
    int l;
    return *s && word_cp(cp_at(s, &l));
}

/* is the character ending just before s (looking back from s) a word character */
static int word_before(const char *start, const char *s)
{
    const char *p = s;
    if (p <= start)
        return 0;
    p--;
    while (p > start && ((unsigned char) *p & 0xC0) == 0x80)
        p--;
    return word_byte_at(p);
}

static char *read_all(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rbe");
    if (!f)
        return NULL;
    Buf b = { 0 };
    char tmp[65536];
    size_t n;
    while ((n = fread(tmp, 1, sizeof tmp, f)) > 0)
        put(&b, tmp, n);
    fclose(f);
    if (len)
        *len = b.len;
    return take(&b);
}

static int write_whole(const char *path, const char *text)
{
    char tmp[4200];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "we");
    if (!f)
        return errno;
    int ok = fputs(text, f) >= 0;
    ok = fclose(f) == 0 && ok;
    if (!ok || rename(tmp, path) != 0) {
        int e = errno ? errno : EIO;
        unlink(tmp);
        return e;
    }
    return 0;
}

int wr_words(const char *text)
{
    /* \w[\w'’-]* */
    int n = 0, l;
    for (const char *p = text; *p;) {
        unsigned long c = cp_at(p, &l);
        if (!word_cp(c)) {
            p += l;
            continue;
        }
        n++;
        p += l;
        for (;;) {
            c = cp_at(p, &l);
            if (!l || !(word_cp(c) || c == '\'' || c == 0x2019 || c == '-'))
                break;
            p += l;
        }
    }
    return n;
}

/* the first line with something on it, and where it ends */
static const char *first_line(const char *text, size_t *len)
{
    for (const char *l = text; *l;) {
        size_t n = strcspn(l, "\n");
        for (size_t i = 0; i < n; i++)
            if (!is_space((unsigned char) l[i])) {
                *len = n;
                return l;
            }
        l += n + (l[n] == '\n');
    }
    return NULL;
}

/* "#…# title" (1 to 6 #, then space): where the title starts, else NULL */
static const char *heading_text(const char *line, size_t len, size_t *tlen)
{
    const char *a = line, *z = line + len;
    while (a < z && is_space((unsigned char) *a))
        a++;
    while (z > a && is_space((unsigned char) z[-1]))
        z--;
    size_t h = 0;
    while (a + h < z && a[h] == '#')
        h++;
    if (h < 1 || h > 6 || a + h >= z || !is_space((unsigned char) a[h]))
        return NULL;
    const char *t = a + h;
    while (t < z && is_space((unsigned char) *t))
        t++;
    *tlen = (size_t) (z - t);
    return t;
}

void wr_title_of(const char *text, const char *fallback, char *out, size_t n)
{
    size_t len, tl;
    const char *l = first_line(text, &len), *t = l ? heading_text(l, len, &tl) : NULL;
    if (t)
        snprintf(out, n, "%.*s", (int) tl, t);
    else
        snprintf(out, n, "%s", fallback);
}

const char *wr_body_of(const char *text)
{
    size_t len, tl;
    const char *l = first_line(text, &len);
    if (l && heading_text(l, len, &tl))
        return l[len] == '\n' ? l + len + 1 : l + len;
    return text;
}

/* Text with an empty line between paragraphs as one line per paragraph (collapse): spaces at line
 * ends go, and every run of newlines (with only spaces between) loses one */
static char *one_line_each(const char *text)
{
    size_t n = strlen(text);
    char *keep = malloc(n + 1);
    if (!keep)
        return strdup(text);
    memset(keep, 1, n);
    for (size_t i = 0; i < n;) {        /* [ \t]+(?=\n) */
        if (text[i] == ' ' || text[i] == '\t') {
            size_t j = i;
            while (j < n && (text[j] == ' ' || text[j] == '\t'))
                j++;
            if (j < n && text[j] == '\n')
                memset(keep + i, 0, j - i);
            i = j;
        } else
            i++;
    }
    for (size_t i = 0; i < n;) {        /* \n(?:[ \t]*\n)+ */
        if (text[i] == '\n') {
            size_t j = i + 1, last = i;
            for (;;) {
                size_t k = j;
                while (k < n && (text[k] == ' ' || text[k] == '\t'))
                    k++;
                if (k < n && text[k] == '\n') {
                    last = k;
                    j = k + 1;
                } else
                    break;
            }
            if (last > i)
                keep[i] = 0;
            i = last + 1;
        } else
            i++;
    }
    Buf b = { 0 };
    for (size_t i = 0; i < n; i++)
        if (keep[i])
            put(&b, text + i, 1);
    free(keep);
    return take(&b);
}

static char *stripped(const char *s)
{
    while (is_space((unsigned char) *s))
        s++;
    size_t n = strlen(s);
    while (n && is_space((unsigned char) s[n - 1]))
        n--;
    return strndup(s, n);
}

/* ---- projects ---- */
void wr_dir(char *out, size_t n)
{
    char dir[1024];
    personas_dir(dir, sizeof dir);
    char *slash = strrchr(dir, '/');        /* ~/AIcove/personas → ~/AIcove */
    if (slash)
        *slash = 0;
    snprintf(out, n, "%s/writing", dir);
}

void wr_folder(const char *id, char *out, size_t n)
{
    char d[1100];
    wr_dir(d, sizeof d);
    snprintf(out, n, "%s/%s", d, id);
}

static int safe_id(const char *s)
{
    if (!*s || strlen(s) > 100 || s[0] == '.' || s[0] == '-')
        return 0;
    for (const char *p = s; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_'))
            return 0;
    return 1;
}

static int chapter_file(const char *s)       /* c\d{3,}\.md */
{
    size_t l = strlen(s), d = 0;
    if (l < 7 || s[0] != 'c' || strcmp(s + l - 3, ".md"))
        return 0;
    for (size_t i = 1; i < l - 3; i++, d++)
        if (s[i] < '0' || s[i] > '9')
            return 0;
    return d >= 3;
}

static void add_ch(WrProject *p, const char *file, int done)
{
    for (int i = 0; i < p->n; i++)
        if (!strcmp(p->ch[i].file, file))
            return;
    WrChapter *t = realloc(p->ch, sizeof *t * (size_t) (p->n + 1));
    if (!t)
        return;
    p->ch = t;
    snprintf(p->ch[p->n].file, sizeof p->ch[0].file, "%s", file);
    p->ch[p->n].done = done;
    p->n++;
}

static void chapter_dir(const WrProject *p, char *out, size_t n)
{
    char f[1200];
    wr_folder(p->id, f, sizeof f);
    snprintf(out, n, "%s/chapters", f);
}

static int by_str(const void *a, const void *b) { return strcmp(*(char *const *) a, *(char *const *) b); }

int wr_read(const char *id, WrProject *p)
{
    memset(p, 0, sizeof *p);
    snprintf(p->id, sizeof p->id, "%s", id);
    snprintf(p->title, sizeof p->title, "%s", id);
    snprintf(p->paragraphs, sizeof p->paragraphs, "lines");
    p->git = 1;
    char path[1300];
    wr_folder(id, path, sizeof path);
    strncat(path, "/" PROJECT_FILE, sizeof path - strlen(path) - 1);
    char *text = read_all(path, NULL);
    if (!text)
        return errno ? errno : ENOENT;
    Buf cast = { 0 };
    int has_paragraphs = 0;
    for (char *save = NULL, *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        size_t l = strlen(line);
        if (l && line[l - 1] == '\r')
            line[--l] = 0;
        char *colon = strchr(line, ':');
        if (!colon)
            continue;
        *colon = 0;
        char *key = stripped(line), *value = stripped(colon + 1);
        for (char *k = key; *k; k++)
            *k = (char) (*k >= 'A' && *k <= 'Z' ? *k + 32 : *k);
        if (!strcmp(key, "title"))
            snprintf(p->title, sizeof p->title, "%s", *value ? value : id);
        else if (!strcmp(key, "author"))
            snprintf(p->author, sizeof p->author, "%s", value);
        else if (!strcmp(key, "persona"))
            snprintf(p->persona, sizeof p->persona, "%s", safe_id(value) ? value : "");
        else if (!strcmp(key, "paragraphs")) {
            snprintf(p->paragraphs, sizeof p->paragraphs, "%s", value);
            has_paragraphs = 1;
        } else if (!strcmp(key, "memory model"))
            snprintf(p->memory_model, sizeof p->memory_model, "%s", safe_id(value) ? value : "");
        else if (!strcmp(key, "git"))
            p->git = strcmp(value, "off") != 0;
        else if (!strcmp(key, "chapter")) {
            char *bar = strchr(value, '|');
            if (bar)
                *bar = 0;
            char *file = stripped(value), *status = bar ? stripped(bar + 1) : strdup("draft");
            if (chapter_file(file))
                add_ch(p, file, status && !strcmp(status, "done"));
            free(file);
            free(status);
        } else if (!strcmp(key, "cast")) {
            *colon = ':';
            putf(&cast, "%s\n", line);
        }
        free(key);
        free(value);
    }
    free(text);
    p->cast = cast.s;
    if (!has_paragraphs)
        snprintf(p->paragraphs, sizeof p->paragraphs, "blank");
    /* Chapter files put there by hand join at the end. */
    char cd[1300];
    chapter_dir(p, cd, sizeof cd);
    DIR *d = opendir(cd);
    if (d) {
        char **names = NULL;
        int nn = 0;
        struct dirent *e;
        while ((e = readdir(d)))
            if (chapter_file(e->d_name)) {
                char **t = realloc(names, sizeof *t * (size_t) (nn + 1));
                if (!t)
                    break;
                names = t;
                names[nn++] = strdup(e->d_name);
            }
        closedir(d);
        if (names)
            qsort(names, (size_t) nn, sizeof *names, by_str);
        for (int i = 0; i < nn; i++) {
            add_ch(p, names[i], 0);
            free(names[i]);
        }
        free(names);
    }
    return 0;
}

int wr_write(const WrProject *p)
{
    char cd[1300], path[1300];
    chapter_dir(p, cd, sizeof cd);
    if (sx_mkdirs(cd, 0755) != 0)
        return errno ? errno : EIO;
    Buf b = { 0 };
    putf(&b, "title: %s\n", p->title);
    if (*p->author)
        putf(&b, "author: %s\n", p->author);
    if (*p->persona)
        putf(&b, "persona: %s\n", p->persona);
    if (*p->memory_model)
        putf(&b, "memory model: %s\n", p->memory_model);
    putf(&b, "paragraphs: %s\ngit: %s\n\n", p->paragraphs, p->git ? "on" : "off");
    for (int i = 0; i < p->n; i++)
        putf(&b, "chapter: %s | %s\n", p->ch[i].file, p->ch[i].done ? "done" : "draft");
    /* the cast lines of the chapters still there, in their order */
    for (int i = 0; p->cast && i < p->n; i++)
        for (const char *l = p->cast; *l;) {
            size_t n = strcspn(l, "\n");
            char *c = strndup(l, n), *colon = c ? strchr(c, ':') : NULL;
            if (colon) {
                char *bar = strchr(colon, '|');
                char *f = bar ? strndup(colon + 1, (size_t) (bar - colon - 1)) : NULL;
                char *fs = f ? stripped(f) : NULL;
                if (fs && !strcmp(fs, p->ch[i].file))
                    putf(&b, "%s\n", c);
                free(f);
                free(fs);
            }
            free(c);
            l += n + (l[n] == '\n');
        }
    wr_folder(p->id, path, sizeof path);
    strncat(path, "/" PROJECT_FILE, sizeof path - strlen(path) - 1);
    int err = write_whole(path, b.s ? b.s : "");
    free(b.s);
    return err;
}

void wr_free(WrProject *p)
{
    free(p->ch);
    free(p->cast);
    p->ch = NULL;
    p->cast = NULL;
    p->n = 0;
}

void wr_free_all(WrProject *p, int n)
{
    for (int i = 0; i < n; i++)
        wr_free(&p[i]);
    free(p);
}

static int by_title(const void *a, const void *b)
{
    return strcasecmp(((const WrProject *) a)->title, ((const WrProject *) b)->title);
}

int wr_load_all(WrProject **out)
{
    *out = NULL;
    char dir[1100];
    wr_dir(dir, sizeof dir);
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!safe_id(e->d_name))
            continue;
        WrProject p;
        if (wr_read(e->d_name, &p) != 0) {
            wr_free(&p);
            continue;
        }
        WrProject *t = realloc(*out, sizeof *t * (size_t) (n + 1));
        if (!t) {
            wr_free(&p);
            break;
        }
        *out = t;
        (*out)[n++] = p;
    }
    closedir(d);
    if (n)
        qsort(*out, (size_t) n, sizeof **out, by_title);
    return n;
}

/* ---- chapters ---- */
char *wr_chapter(const WrProject *p, const char *file)
{
    char cd[1300], path[1400];
    chapter_dir(p, cd, sizeof cd);
    snprintf(path, sizeof path, "%s/%s", cd, file);
    char *t = read_all(path, NULL);
    return t ? t : strdup("");
}

int wr_save_chapter(const WrProject *p, const char *file, const char *text)
{
    char cd[1300], path[1400];
    chapter_dir(p, cd, sizeof cd);
    if (sx_mkdirs(cd, 0755) != 0)
        return errno ? errno : EIO;
    snprintf(path, sizeof path, "%s/%s", cd, file);
    return write_whole(path, text);
}

static void free_file(const WrProject *p, char *out, size_t n)
{
    char cd[1300];
    chapter_dir(p, cd, sizeof cd);
    for (int k = 1;; k++) {
        snprintf(out, n, "c%03d.md", k);
        int taken = 0;
        for (int i = 0; i < p->n && !taken; i++)
            taken = !strcmp(p->ch[i].file, out);
        char path[1400];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", cd, out);
        if (!taken && lstat(path, &st) != 0)
            return;
    }
}

int wr_add_chapter(WrProject *p, const char *title, const char *body, const char *after, char *out, size_t on)
{
    char file[16];
    free_file(p, file, sizeof file);
    char *b = stripped(body ? body : ""), *lines = one_line_each(b), *text = NULL;
    free(b);
    if (asprintf(&text, "# %s\n%s\n", title, lines) < 0)
        text = NULL;
    free(lines);
    int err = text ? wr_save_chapter(p, file, text) : ENOMEM;
    free(text);
    if (err)
        return err;
    int at = p->n;
    for (int i = 0; after && i < p->n; i++)
        if (!strcmp(p->ch[i].file, after))
            at = i + 1;
    WrChapter *t = realloc(p->ch, sizeof *t * (size_t) (p->n + 1));
    if (!t)
        return ENOMEM;
    p->ch = t;
    memmove(&p->ch[at + 1], &p->ch[at], sizeof *p->ch * (size_t) (p->n - at));
    snprintf(p->ch[at].file, sizeof p->ch[0].file, "%s", file);
    p->ch[at].done = 0;
    p->n++;
    if (out)
        snprintf(out, on, "%s", file);
    return wr_write(p);
}

int wr_delete_chapter(WrProject *p, const char *file)
{
    char folder[1200], trash[1300], cd[1300], from[1400], to[1500], when[32];
    wr_folder(p->id, folder, sizeof folder);
    snprintf(trash, sizeof trash, "%s/.trash", folder);
    sx_mkdirs(trash, 0755);
    chapter_dir(p, cd, sizeof cd);
    snprintf(from, sizeof from, "%s/%s", cd, file);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(when, sizeof when, "%Y%m%d-%H%M%S", &tm);
    snprintf(to, sizeof to, "%s/%.*s-%s.md", trash, (int) strlen(file) - 3, file, when);
    struct stat st;
    if (lstat(from, &st) == 0 && rename(from, to) != 0)
        return errno;
    for (int i = 0; i < p->n; i++)
        if (!strcmp(p->ch[i].file, file)) {
            memmove(&p->ch[i], &p->ch[i + 1], sizeof *p->ch * (size_t) (p->n - i - 1));
            p->n--;
            break;
        }
    return wr_write(p);
}

void wr_move_chapter(WrProject *p, const char *file, int step)
{
    for (int i = 0; i < p->n; i++)
        if (!strcmp(p->ch[i].file, file)) {
            int j = i + step;
            if (j >= 0 && j < p->n) {
                WrChapter t = p->ch[i];
                p->ch[i] = p->ch[j];
                p->ch[j] = t;
                wr_write(p);
            }
            return;
        }
}

void wr_set_status(WrProject *p, const char *file, int done)
{
    for (int i = 0; i < p->n; i++)
        if (!strcmp(p->ch[i].file, file))
            p->ch[i].done = done;
    wr_write(p);
}

/* ---- versions ---- */
static int git(const WrProject *p, char **out, ...)
{
    char folder[1200];
    wr_folder(p->id, folder, sizeof folder);
    char *argv[32] = { "git", "-c", "user.name=AIcove", "-c", "user.email=aicove@localhost" };
    int n = 5;
    va_list ap;
    va_start(ap, out);
    for (char *a; n < 31 && (a = va_arg(ap, char *));)
        argv[n++] = a;
    va_end(ap);
    argv[n] = NULL;
    char *o = NULL;
    int code = sx_run(argv, "", folder, SX_RUN_STDERR, &o);
    if (out)
        *out = o;
    else
        free(o);
    return code;
}

char *wr_commit(const WrProject *p, const char *message)
{
    if (!p->git)
        return strdup("");
    char folder[1200], gitdir[1300], ignore[1300];
    wr_folder(p->id, folder, sizeof folder);
    snprintf(gitdir, sizeof gitdir, "%s/.git", folder);
    snprintf(ignore, sizeof ignore, "%s/.gitignore", folder);
    struct stat st;
    char *out = NULL;
    if (stat(gitdir, &st) != 0) {
        if (git(p, &out, "init", "-q", NULL) != 0) {
            char *e = NULL;
            if (asprintf(&e, "git init: %s", out ? out : "") < 0)
                e = NULL;
            free(out);
            return e ? e : strdup("git init failed");
        }
        free(out);
        write_whole(ignore, IGNORED);
    }
    char *had = read_all(ignore, NULL);
    int missing = 0;
    char copy[sizeof IGNORED];
    snprintf(copy, sizeof copy, "%s", IGNORED);
    for (char *save = NULL, *l = strtok_r(copy, "\n", &save); l && !missing; l = strtok_r(NULL, "\n", &save)) {
        int found = 0;
        for (const char *h = had ? had : ""; *h && !found;) {
            size_t n = strcspn(h, "\n");
            found = n == strlen(l) && !strncmp(h, l, n);
            h += n + (h[n] == '\n');
        }
        missing = !found;
    }
    free(had);
    if (missing) {                      /* Suggestions and talks are work in progress, not versions of the text. */
        write_whole(ignore, IGNORED);
        git(p, NULL, "rm", "-r", "-q", "--cached", "--ignore-unmatch", "suggestions", "talk", NULL);
    }
    git(p, NULL, "add", "-A", NULL);
    if (git(p, NULL, "diff", "--cached", "--quiet", NULL) != 0) {
        out = NULL;
        if (git(p, &out, "commit", "-q", "-m", (char *) message, NULL) != 0) {
            char *e = NULL;
            if (asprintf(&e, "git commit: %s", out ? out : "") < 0)
                e = NULL;
            free(out);
            return e ? e : strdup("git commit failed");
        }
        free(out);
    }
    return strdup("");
}

static void new_id(const char *name, char *out, size_t n)
{
    char base[48];
    size_t b = 0;
    int dash = 0;
    for (const char *p = name; *p && b < 40; p++) {
        char c = *p >= 'A' && *p <= 'Z' ? (char) (*p + 32) : *p;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            if (dash && b)
                base[b++] = '-';
            if (b < 40)
                base[b++] = c;
            dash = 0;
        } else
            dash = 1;
    }
    while (b && base[b - 1] == '-')
        b--;
    base[b] = 0;
    if (!b)
        snprintf(base, sizeof base, "project");
    char folder[1300];
    struct stat st;
    snprintf(out, n, "%s", base);
    wr_folder(out, folder, sizeof folder);
    for (int k = 2; stat(folder, &st) == 0; k++) {
        snprintf(out, n, "%s-%d", base, k);
        wr_folder(out, folder, sizeof folder);
    }
}

int wr_create(const char *title, int n, char *const *titles, char *const *bodies, int git_on, char *id, size_t idn)
{
    WrProject p = { 0 };
    new_id(title, p.id, sizeof p.id);
    snprintf(p.title, sizeof p.title, "%s", title);
    snprintf(p.paragraphs, sizeof p.paragraphs, "lines");
    p.git = git_on;
    int err = wr_write(&p);
    for (int i = 0; !err && i < n; i++)
        err = wr_add_chapter(&p, titles[i], bodies[i], NULL, NULL, 0);
    if (!err)
        free(wr_commit(&p, "Started"));
    if (id)
        snprintf(id, idn, "%s", p.id);
    wr_free(&p);
    return err;
}

int wr_trash(const char *id)
{
    char dir[1100], dest[1200], from[1300], to[1400], when[32];
    wr_dir(dir, sizeof dir);
    snprintf(dest, sizeof dest, "%s/.trash", dir);
    sx_mkdirs(dest, 0755);
    wr_folder(id, from, sizeof from);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(when, sizeof when, "%Y%m%d-%H%M%S", &tm);
    snprintf(to, sizeof to, "%s/%s-%s", dest, id, when);
    return rename(from, to) == 0 ? 0 : errno;
}

/* a text with empty lines between paragraphs as Writing keeps it: one line per paragraph */
char *wr_lines(const char *text)
{
    return one_line_each(text ? text : "");
}

int wr_to_lines(WrProject *p)
{
    for (int i = 0; i < p->n; i++) {
        char *old = wr_chapter(p, p->ch[i].file), *new = one_line_each(old);
        if (strcmp(old, new))
            wr_save_chapter(p, p->ch[i].file, new);
        free(old);
        free(new);
    }
    snprintf(p->paragraphs, sizeof p->paragraphs, "lines");
    int err = wr_write(p);
    free(wr_commit(p, "One line per paragraph"));
    return err;
}

/* ---- import ---- */
/* CHAPTER_LINE, fullmatch on a stripped line (by hand: C's regex has no lookahead):
 *   #{0,6}\s*(?: (?i:(chapter|chap\.|ch\.|kapitel|part|teil|book|buch)\s+(?!(end\s+)?(summary|notes)\b)[\w.-]+\b(\s*[:.|\-–—]\s*.*)?)
 *              | (?i:(prolog(ue)?|epilog(ue)?|interlude|zwischenspiel|afterword|nachwort)\b(\s*[:.|\-–—]\s*.*)?)
 *              | \d{1,3}\.? | [IVXLC]{2,7}\.? | [IVX]\. ) */
static int sep_at(const char *s, size_t *len)      /* [:.|\-–—] */
{
    if (*s == ':' || *s == '.' || *s == '|' || *s == '-') {
        *len = 1;
        return 1;
    }
    if (!strncmp(s, "–", 3) || !strncmp(s, "—", 3)) {
        *len = 3;
        return 1;
    }
    return 0;
}

static int rest_ok(const char *s)             /* (\s*[sep]\s*.*)? to the end */
{
    if (!*s)
        return 1;
    while (is_space((unsigned char) *s))
        s++;
    size_t l;
    return sep_at(s, &l) && !strchr(s, '\n');
}

static int word_at(const char *s, const char *w)    /* w, case-insensitive, then not a word character */
{
    size_t l = strlen(w);
    return !strncasecmp(s, w, l) && !word_byte_at(s + l);
}

static int chapter_line(const char *s)
{
    while (*s == '#' && *s)
        s++;
    /* #{0,6}: more than 6 can't match the rest anyway (it would start with #) */
    while (is_space((unsigned char) *s))
        s++;
    static const char *const KEYS[] = { "chapter", "chap.", "ch.", "kapitel", "part", "teil", "book", "buch", NULL };
    for (int k = 0; KEYS[k]; k++) {
        size_t kl = strlen(KEYS[k]);
        if (strncasecmp(s, KEYS[k], kl))
            continue;
        const char *p = s + kl;
        if (!is_space((unsigned char) *p))
            continue;
        while (is_space((unsigned char) *p))
            p++;
        /* (?!(?:end\s+)?(?:summary|notes)\b) */
        const char *q = p;
        if (!strncasecmp(q, "end", 3) && is_space((unsigned char) q[3])) {
            const char *r = q + 3;
            while (is_space((unsigned char) *r))
                r++;
            if (word_at(r, "summary") || word_at(r, "notes"))
                continue;
        }
        if (word_at(q, "summary") || word_at(q, "notes"))
            continue;
        size_t run = 0;                 /* [\w.-]+ then \b, backing off (whole characters) */
        size_t ends[256];
        int ne = 0;
        for (;;) {
            int cl;
            unsigned long c = cp_at(p + run, &cl);
            if (!cl || !(word_cp(c) || c == '.' || c == '-') || ne == 256)
                break;
            run += (size_t) cl;
            ends[ne++] = run;
        }
        for (int k = ne - 1; k >= 0; k--) {
            size_t l = ends[k];
            int a = word_before(p, p + l), b = word_byte_at(p + l);
            if (a != b && rest_ok(p + l))
                return 1;
        }
    }
    static const char *const ALONE[] = { "prologue", "prolog", "epilogue", "epilog", "interlude", "zwischenspiel",
                                         "afterword", "nachwort", NULL };
    for (int k = 0; ALONE[k]; k++)
        if (word_at(s, ALONE[k]) && rest_ok(s + strlen(ALONE[k])))
            return 1;
    size_t d = 0;                       /* \d{1,3}\.? */
    while (s[d] >= '0' && s[d] <= '9')
        d++;
    if (d >= 1 && d <= 3 && (!s[d] || (s[d] == '.' && !s[d + 1])))
        return 1;
    size_t r = 0;                       /* [IVXLC]{2,7}\.? | [IVX]\. */
    while (s[r] && strchr("IVXLC", s[r]))
        r++;
    if (r >= 2 && r <= 7 && (!s[r] || (s[r] == '.' && !s[r + 1])))
        return 1;
    if (r == 1 && strchr("IVX", s[0]) && s[1] == '.' && !s[2])
        return 1;
    return 0;
}

/* HTML to Markdown, as far as a story needs it: paragraphs, headings, italics, bold, scene breaks,
 * quotes, lists. Everything else becomes its text. (AIcove's ToMarkdown) */
typedef struct {
    Buf out, line;
    int skip, heading, quote, first;
} Md;

static int in(const char *tag, const char *const *list)
{
    for (int i = 0; list[i]; i++)
        if (!strcmp(tag, list[i]))
            return 1;
    return 0;
}
static const char *const BLOCKS[] = { "p", "div", "section", "article", "blockquote", "li", "ul", "ol", "tr", "table",
                                      "h1", "h2", "h3", "h4", "h5", "h6", "dd", "dt", "dl", "pre", "center", "header",
                                      "footer", NULL };
static const char *const SKIP[] = { "script", "style", "head", "title", "noscript", "svg", "nav", "button", "form", NULL };

static void out_par(Md *m, const char *p)
{
    if (m->out.len)
        put(&m->out, "\n", 1);
    puts_(&m->out, p);
}

static int all_of(const char *s, const char *set)
{
    for (; *s; s++)
        if (!strchr(set, *s))
            return 0;
    return 1;
}

/* a scene break: [~#=_•·\-–—]{3,} (marks alone), or ([~#=_•·\-–—]\s+){2,}[~#=_•·\-–—] (single marks, spaced) */
static size_t mark_at(const char *p)
{
    if (*p && strchr("~#=_-", *p))
        return 1;
    if (!strncmp(p, "•", 3) || !strncmp(p, "–", 3) || !strncmp(p, "—", 3))
        return 3;
    if (!strncmp(p, "·", 2))
        return 2;
    return 0;
}

static int break_line(const char *t)
{
    int marks = 0, spaces = 0, run = 0, longest = 0;
    for (const char *p = t; *p;) {
        size_t l = mark_at(p);
        if (l) {
            marks++;
            run++;
            if (run > longest)
                longest = run;
            p += l;
        } else if (is_space((unsigned char) *p) && run) {
            while (is_space((unsigned char) *p))
                p++;
            spaces++;
            run = 0;
            if (!*p)
                return 0;       /* ends in a space: neither */
        } else
            return 0;
    }
    if (!spaces)
        return marks >= 3;
    return longest == 1 && marks >= 3;
}

static void md_flush(Md *m)
{
    /* re.sub(r"[ \t\r\n\xa0]+", " ", line).strip() */
    Buf t = { 0 };
    const char *s = m->line.s ? m->line.s : "";
    for (const char *p = s; *p;) {
        if (is_space((unsigned char) *p) || (*p == '\xc2' && p[1] == '\xa0')) {
            while (is_space((unsigned char) *p) || (*p == '\xc2' && p[1] == '\xa0'))
                p += *p == '\xc2' ? 2 : 1;
            put(&t, " ", 1);
            continue;
        }
        put(&t, p++, 1);
    }
    free(m->line.s);
    m->line = (Buf) { 0 };
    char *text = stripped(t.s ? t.s : "");
    free(t.s);
    if (all_of(text, "* ")) {
        /* Markup around nothing ("* *"), or a scene break written as stars. */
        int stars = 0;
        for (const char *p = text; *p; p++)
            stars += *p == '*';
        if (stars >= 3 && text[0] == '*' && text[strlen(text) - 1] == '*' && !m->heading)
            out_par(m, "* * *");
        free(text);
        return;
    }
    if (break_line(text)) {
        out_par(m, "* * *");
        free(text);
        return;
    }
    Buf p = { 0 };
    if (m->heading) {
        for (int i = 0; i < m->heading; i++)
            put(&p, "#", 1);
        const char *a = text, *z = text + strlen(text);
        while (a < z && (*a == '*' || *a == ' '))
            a++;
        while (z > a && (z[-1] == '*' || z[-1] == ' '))
            z--;
        put(&p, " ", 1);
        put(&p, a, (size_t) (z - a));
    } else if (m->quote) {
        puts_(&p, "> ");
        puts_(&p, text);
    } else
        puts_(&p, text);
    out_par(m, p.s ? p.s : "");
    free(p.s);
    free(text);
}

static void unescape_into(Buf *b, const char *s, size_t n)
{
    static const struct {
        const char *name, *utf8;
    } E[] = { { "amp", "&" }, { "lt", "<" }, { "gt", ">" }, { "quot", "\"" }, { "apos", "'" }, { "nbsp", "\xc2\xa0" },
              { "mdash", "—" }, { "ndash", "–" }, { "hellip", "…" }, { "lsquo", "‘" }, { "rsquo", "’" },
              { "ldquo", "“" }, { "rdquo", "”" }, { "laquo", "«" }, { "raquo", "»" }, { "copy", "©" },
              { "middot", "·" }, { "bull", "•" }, { "shy", "\xc2\xad" }, { "auml", "ä" }, { "ouml", "ö" },
              { "uuml", "ü" }, { "Auml", "Ä" }, { "Ouml", "Ö" }, { "Uuml", "Ü" }, { "szlig", "ß" },
              { "eacute", "é" }, { "egrave", "è" }, { "aacute", "á" }, { "oacute", "ó" }, { "iacute", "í" } };
    for (size_t i = 0; i < n;) {
        if (s[i] == '&') {
            const char *semi = memchr(s + i, ';', n - i < 12 ? n - i : 12);
            if (semi) {
                size_t l = (size_t) (semi - s - i - 1);
                if (s[i + 1] == '#') {
                    char num[16];
                    snprintf(num, sizeof num, "%.*s", (int) (l - 1), s + i + 2);
                    char *end;
                    unsigned long c = num[0] == 'x' || num[0] == 'X' ? strtoul(num + 1, &end, 16) : strtoul(num, &end, 10);
                    if (!*end && c) {
                        char u[5] = { 0 };
                        if (c < 0x80)
                            u[0] = (char) c;
                        else if (c < 0x800) {
                            u[0] = (char) (0xC0 | c >> 6);
                            u[1] = (char) (0x80 | (c & 63));
                        } else if (c < 0x10000) {
                            u[0] = (char) (0xE0 | c >> 12);
                            u[1] = (char) (0x80 | (c >> 6 & 63));
                            u[2] = (char) (0x80 | (c & 63));
                        } else {
                            u[0] = (char) (0xF0 | c >> 18);
                            u[1] = (char) (0x80 | (c >> 12 & 63));
                            u[2] = (char) (0x80 | (c >> 6 & 63));
                            u[3] = (char) (0x80 | (c & 63));
                        }
                        puts_(b, u);
                        i += l + 2;
                        continue;
                    }
                } else
                    for (size_t k = 0; k < sizeof E / sizeof E[0]; k++)
                        if (strlen(E[k].name) == l && !strncmp(s + i + 1, E[k].name, l)) {
                            puts_(b, E[k].utf8);
                            i += l + 2;
                            goto next;
                        }
            }
        }
        put(b, s + i, 1);
        i++;
    next:;
    }
}

/* "* word *" -> " *word* ", and "*" before punctuation without a space, double spaces single */
static char *fix_markers(const char *p)
{
    Buf b = { 0 };
    size_t n = strlen(p);
    for (size_t i = 0; i < n;) {
        if (p[i] == '*') {
            size_t m = p[i + 1] == '*' ? 2 : 1;
            size_t j = i + m, sp = 0;
            while (j + sp < n && is_space((unsigned char) p[j + sp]))
                sp++;
            if (sp) {                   /* (\*{1,2})(\s+)([^*]+?)(\s+)\1 */
                size_t k = j + sp;
                while (k < n && p[k] != '*')
                    k++;
                if (k < n && k + m <= n && !strncmp(p + k, m == 2 ? "**" : "*", m) && (m == 2 || p[k + 1] != '*' || 1)) {
                    size_t e = k;       /* the spaces before the closing marker */
                    while (e > j + sp && is_space((unsigned char) p[e - 1]))
                        e--;
                    if (e < k && e > j + sp) {
                        put(&b, p + j, sp);
                        put(&b, p + i, m);
                        put(&b, p + j + sp, e - j - sp);
                        put(&b, p + i, m);
                        put(&b, p + e, k - e);
                        i = k + m;
                        continue;
                    }
                }
            }
        }
        put(&b, p + i, 1);
        i++;
    }
    char *t = take(&b);
    if (!strcmp(t, "* * *"))
        return t;
    Buf c = { 0 };                      /* re.sub(r" {2,}", " "), then (\*) +([.,;:!?…]) -> \1\2 */
    for (const char *q = t; *q;) {
        if (*q == ' ' && q[1] == ' ') {
            while (*q == ' ')
                q++;
            put(&c, " ", 1);
            continue;
        }
        put(&c, q++, 1);
    }
    free(t);
    t = take(&c);
    Buf d = { 0 };
    for (const char *q = t; *q;) {
        if (*q == '*' && q[1] == ' ') {
            const char *r = q + 1;
            while (*r == ' ')
                r++;
            if (*r && (strchr(".,;:!?", *r) || !strncmp(r, "…", 3))) {
                put(&d, "*", 1);
                q = r;
                continue;
            }
        }
        put(&d, q++, 1);
    }
    free(t);
    return take(&d);
}

static char *html_to_markdown(const char *h)
{
    Md m = { 0 };
    for (const char *p = h; *p;) {
        if (*p == '<') {
            if (!strncmp(p, "<!--", 4)) {       /* a comment */
                const char *e = strstr(p + 4, "-->");
                p = e ? e + 3 : p + strlen(p);
                continue;
            }
            const char *e = strchr(p, '>');
            if (!e)
                break;
            int end = p[1] == '/';
            const char *t = p + 1 + end;
            char tag[16];
            size_t l = 0;
            while (l < sizeof tag - 1 && ((t[l] >= 'a' && t[l] <= 'z') || (t[l] >= 'A' && t[l] <= 'Z') || (t[l] >= '0' && t[l] <= '9')))
                tag[l] = (char) (t[l] >= 'A' && t[l] <= 'Z' ? t[l] + 32 : t[l]), l++;
            tag[l] = 0;
            p = e + 1;
            if (!l)
                continue;
            int self_closing = e > t && e[-1] == '/';
            if (!end) {
                if (in(tag, SKIP) && !self_closing)
                    m.skip++;
                if (m.skip)
                    continue;
                if (in(tag, BLOCKS)) {
                    md_flush(&m);
                    if (tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6' && !tag[2])
                        m.heading = tag[1] - '0';
                    else if (!strcmp(tag, "blockquote"))
                        m.quote++;
                    else if (!strcmp(tag, "li"))
                        puts_(&m.line, "- ");
                } else if (!strcmp(tag, "br"))
                    md_flush(&m);
                else if (!strcmp(tag, "hr")) {
                    md_flush(&m);
                    out_par(&m, "* * *");
                } else if (!strcmp(tag, "em") || !strcmp(tag, "i") || !strcmp(tag, "cite"))
                    puts_(&m.line, "*");
                else if (!strcmp(tag, "strong") || !strcmp(tag, "b"))
                    puts_(&m.line, "**");
            } else {
                if (in(tag, SKIP)) {
                    if (m.skip)
                        m.skip--;
                    continue;
                }
                if (m.skip)
                    continue;
                if (in(tag, BLOCKS)) {
                    md_flush(&m);
                    if (tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6' && !tag[2])
                        m.heading = 0;
                    else if (!strcmp(tag, "blockquote") && m.quote)
                        m.quote--;
                } else if (!strcmp(tag, "em") || !strcmp(tag, "i") || !strcmp(tag, "cite"))
                    puts_(&m.line, "*");
                else if (!strcmp(tag, "strong") || !strcmp(tag, "b"))
                    puts_(&m.line, "**");
            }
            continue;
        }
        const char *e = strchr(p, '<');
        size_t n = e ? (size_t) (e - p) : strlen(p);
        if (!m.skip)
            unescape_into(&m.line, p, n);
        p += n;
    }
    md_flush(&m);
    /* each paragraph's markers set right */
    Buf out = { 0 };
    for (const char *l = m.out.s ? m.out.s : ""; *l;) {
        size_t n = strcspn(l, "\n");
        char *par = strndup(l, n), *f = fix_markers(par);
        puts_(&out, f);
        put(&out, "\n", 1);
        free(par);
        free(f);
        l += n + (l[n] == '\n');
    }
    free(m.out.s);
    free(m.line.s);
    return take(&out);
}

/* Text out of a PDF: lines put back into paragraphs, page numbers and hyphenation at line ends
 * taken out. */
static int page_number_line(const char *s)    /* \s*(page\s*)?\d+(\s*(of|/)\s*\d+)?\s* */
{
    while (is_space((unsigned char) *s))
        s++;
    if (!strncasecmp(s, "page", 4)) {
        s += 4;
        while (is_space((unsigned char) *s))
            s++;
    }
    if (!(*s >= '0' && *s <= '9'))
        return 0;
    while (*s >= '0' && *s <= '9')
        s++;
    const char *r = s;
    while (is_space((unsigned char) *r))
        r++;
    if (!strncasecmp(r, "of", 2) || *r == '/') {
        r += *r == '/' ? 1 : 2;
        while (is_space((unsigned char) *r))
            r++;
        if (*r >= '0' && *r <= '9') {
            while (*r >= '0' && *r <= '9')
                r++;
            s = r;
        }
    }
    while (is_space((unsigned char) *s))
        s++;
    return !*s;
}

static int all_digits_line(const char *s)
{
    while (is_space((unsigned char) *s))
        s++;
    if (!(*s >= '0' && *s <= '9'))
        return 0;
    while (*s >= '0' && *s <= '9')
        s++;
    while (is_space((unsigned char) *s))
        s++;
    return !*s;
}

static int blank(const char *s)
{
    for (; *s; s++)
        if (!is_space((unsigned char) *s))
            return 0;
    return 1;
}

static size_t u8len(const char *s)
{
    size_t n = 0;
    for (; *s; s++)
        n += ((unsigned char) *s & 0xC0) != 0x80;
    return n;
}

static int by_int(const void *a, const void *b) { return *(const int *) a - *(const int *) b; }

static char *reflow(const char *text)
{
    char **lines = NULL;
    int nl = 0;
    char *copy = strdup(text);
    for (char *page = copy, *pe; page; page = pe ? pe + 1 : NULL) {
        pe = strchr(page, '\f');
        if (pe)
            *pe = 0;
        char **pl = NULL;
        int np = 0;
        for (char *l = page, *e;; l = e + 1) {
            e = strchr(l, '\n');
            if (e)
                *e = 0;
            char **t = realloc(pl, sizeof *t * (size_t) (np + 1));
            if (!t)
                break;
            pl = t;
            pl[np++] = l;
            if (!e)
                break;
        }
        /* A page number alone on the first or last line of a page. */
        while (np && blank(pl[np - 1]))
            np--;
        if (np && page_number_line(pl[np - 1]))
            np--;
        int from = np && all_digits_line(pl[0]) ? 1 : 0;
        for (int i = from; i < np; i++) {
            char **t = realloc(lines, sizeof *t * (size_t) (nl + 1));
            if (!t)
                break;
            lines = t;
            lines[nl++] = pl[i];
        }
        free(pl);
    }
    int full = 0, blanks = 0;
    int *lens = malloc(sizeof *lens * (size_t) (nl + 1));
    for (int i = 0; i < nl; i++) {
        if (blank(lines[i]))
            blanks++;
        else if (lens)
            lens[full++] = (int) u8len(lines[i]);
    }
    if (!full) {
        free(lens);
        free(lines);
        free(copy);
        return strdup("");
    }
    /* Without empty lines between paragraphs, a line clearly shorter than most ends one. */
    qsort(lens, (size_t) full, sizeof *lens, by_int);
    int width = lens[full * 3 / 4];
    free(lens);
    int by_length = blanks < full / 20.0;
    Buf out = { 0 }, cur = { 0 };
    for (int i = 0; i < nl; i++) {
        char *s = stripped(lines[i]);
        if (!*s) {
            if (cur.len) {
                putf(&out, "%s\n", cur.s);
                free(cur.s);
                cur = (Buf) { 0 };
            }
            free(s);
            continue;
        }
        if (chapter_line(s) && u8len(s) < 80) {
            if (cur.len) {
                putf(&out, "%s\n", cur.s);
                free(cur.s);
                cur = (Buf) { 0 };
            }
            putf(&out, "%s\n", s);
            free(s);
            continue;
        }
        unsigned char c0 = (unsigned char) s[0];
        int lower = (c0 >= 'a' && c0 <= 'z') || (c0 == 0xC3 && (unsigned char) s[1] >= 0x9F);
        if (cur.len && cur.s[cur.len - 1] == '-' && lower) {
            cur.s[--cur.len] = 0;
            puts_(&cur, s);
        } else {
            if (cur.len)
                put(&cur, " ", 1);
            puts_(&cur, s);
        }
        if (by_length && (double) u8len(s) < width * 0.8) {
            putf(&out, "%s\n", cur.s ? cur.s : "");
            free(cur.s);
            cur = (Buf) { 0 };
        }
        free(s);
    }
    if (cur.len)
        putf(&out, "%s\n", cur.s);
    free(cur.s);
    free(lines);
    free(copy);
    if (!out.len)
        puts_(&out, "\n");
    return take(&out);
}

char *wr_read_file(const char *path, char *why, size_t wn)
{
    const char *dot = strrchr(path, '.'), *slash = strrchr(path, '/');
    char ending[16] = "";
    if (dot && (!slash || dot > slash))
        snprintf(ending, sizeof ending, "%s", dot);
    for (char *e = ending; *e; e++)
        *e = (char) (*e >= 'A' && *e <= 'Z' ? *e + 32 : *e);
    if (!strcmp(ending, ".pdf")) {
        char *out = NULL;
        char *argv[] = { "pdftotext", "-enc", "UTF-8", (char *) path, "-", NULL };
        int code = sx_run(argv, NULL, NULL, SX_RUN_STDERR, &out);
        if (code == 127) {
            snprintf(why, wn, "%s", "pdftotext is missing (it comes with poppler)");
            free(out);
            return NULL;
        }
        if (code != 0) {
            snprintf(why, wn, "pdftotext: %.300s", out ? out : "");
            free(out);
            return NULL;
        }
        char *t = reflow(out ? out : "");
        free(out);
        return t;
    }
    size_t len;
    char *raw = read_all(path, &len);
    if (!raw) {
        snprintf(why, wn, "%s", strerror(errno));
        return NULL;
    }
    /* UTF-8, else Windows' own (cp1252, close to Latin-1) */
    int utf8 = 1;
    for (size_t i = 0; i < len && utf8;) {
        unsigned char c = (unsigned char) raw[i];
        size_t k = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        if (!k || i + k > len)
            utf8 = 0;
        for (size_t j = 1; utf8 && j < k; j++)
            utf8 = ((unsigned char) raw[i + j] & 0xC0) == 0x80;
        i += k ? k : 1;
    }
    if (!utf8) {
        char *u = sx_latin1_to_utf8(raw, len);
        free(raw);
        raw = u ? u : strdup("");
    }
    const char *s = raw;
    while (is_space((unsigned char) *s))
        s++;
    if (!strcmp(ending, ".html") || !strcmp(ending, ".htm") || !strcmp(ending, ".xhtml") ||
        !strncasecmp(s, "<!doctype html", 14) || !strncasecmp(s, "<html", 5)) {
        char *t = html_to_markdown(raw);
        free(raw);
        return t;
    }
    Buf b = { 0 };                      /* \r\n -> \n */
    for (const char *p = raw; *p; p++)
        if (!(*p == '\r' && p[1] == '\n'))
            put(&b, p, 1);
    free(raw);
    return take(&b);
}

int wr_split(const char *text, int how, const char *start, char ***titles, char ***bodies, int **chapter)
{
    Buf norm = { 0 };
    for (const char *p = text; *p; p++)
        if (!(*p == '\r' && p[1] == '\n'))
            put(&norm, p, 1);
    char *t = take(&norm), *st = stripped(start ? start : "");
    for (char *c = st; *c; c++)
        *c = (char) (*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
    int n = 0, cap = 16;
    *titles = malloc(sizeof **titles * (size_t) cap);
    *bodies = malloc(sizeof **bodies * (size_t) cap);
    *chapter = malloc(sizeof **chapter * (size_t) cap);
    char *title = strdup("");
    Buf body = { 0 };
    int is_ch = 0, body_lines = 0;
#define PIECE()                                                                     \
    do {                                                                            \
        char *bs = stripped(body.s ? body.s : "");                                  \
        if (*title || *bs) {                                                        \
            if (n == cap) {                                                         \
                cap *= 2;                                                           \
                *titles = realloc(*titles, sizeof **titles * (size_t) cap);         \
                *bodies = realloc(*bodies, sizeof **bodies * (size_t) cap);         \
                *chapter = realloc(*chapter, sizeof **chapter * (size_t) cap);      \
            }                                                                       \
            (*titles)[n] = strdup(*title ? title : "Before the first chapter");     \
            (*bodies)[n] = bs;                                                      \
            (*chapter)[n] = is_ch;                                                  \
            n++;                                                                    \
        } else                                                                      \
            free(bs);                                                               \
    } while (0)
    for (char *l = t, *e;; l = e + 1) {
        e = strchr(l, '\n');
        if (e)
            *e = 0;
        char *s = stripped(l);
        int head = 0;
        if (*s && u8len(s) <= 120) {
            if (how == 0)
                head = chapter_line(s);
            else if (how == 1) {
                size_t h = 0;
                while (s[h] == '#')
                    h++;
                head = h >= 1 && h <= 3 && is_space((unsigned char) s[h]);
                if (head) {
                    const char *q = s + h;
                    while (is_space((unsigned char) *q))
                        q++;
                    head = *q != 0;
                }
            } else if (how == 2 && *st) {
                const char *q = s;
                while (*q == '#' || *q == ' ')
                    q++;
                head = !strncasecmp(q, st, strlen(st));
            }
        }
        if (head) {
            PIECE();
            free(title);
            free(body.s);
            body = (Buf) { 0 };
            body_lines = 0;
            const char *q = s;          /* re.sub(r"^#+\s*", "", line.strip()).strip("* ") */
            if (*q == '#') {
                while (*q == '#')
                    q++;
                while (is_space((unsigned char) *q))
                    q++;
            }
            const char *z = q + strlen(q);
            while (q < z && (*q == '*' || *q == ' '))
                q++;
            while (z > q && (z[-1] == '*' || z[-1] == ' '))
                z--;
            title = strndup(q, (size_t) (z - q));
            is_ch = 1;
        } else {
            if (body_lines++)
                put(&body, "\n", 1);
            puts_(&body, l);
        }
        free(s);
        if (!e)
            break;
    }
    PIECE();
#undef PIECE
    free(title);
    free(body.s);
    free(t);
    free(st);
    if (n == 1 && !(*chapter)[0]) {
        free((*titles)[0]);
        (*titles)[0] = strdup("Chapter 1");
        (*chapter)[0] = 1;
    }
    return n;
}

void wr_pieces_free(int n, char **titles, char **bodies, int *chapter)
{
    for (int i = 0; i < n; i++) {
        free(titles[i]);
        free(bodies[i]);
    }
    free(titles);
    free(bodies);
    free(chapter);
}
