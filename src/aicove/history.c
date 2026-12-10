/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Saved chats. Each chat is a plain text file in its persona's folder, chats/<when it began>.txt
 * (2026-12-01-184512.txt), written again after every message, so nothing is lost and there's no
 * Save. Easy to read and to change by hand:
 *
 *   >> you
 *   Hello, who are you?
 *
 *   >> Buddy
 *   I'm Buddy …
 *
 * First lines (none: as the persona has it): "title: …" a name you gave it (kept when the chat is
 * written again), "model: …" the model that answered a job's run (shown as a note on top; kept),
 * "tools: web, pictures" what the chat may use,
 * "thinking: on|off", "length: short|medium|long", "style: factual|creative|story".
 * A ">> " line starts a message: "you" is you, "picture" a picture it made (its file, in the
 * persona's folder: pictures/…), any other name the persona (its name is only for
 * reading; renamed later, the chat still loads). A line of a message that itself begins with ">>"
 * is saved with a space in front. Notes (errors, hints) aren't saved. An answer the model thought
 * about first has its thinking between ">>> thinking" and ">>> answer" (shown only, never sent).
 * A long chat's summary (longchat.c) comes before the messages: ">>> so far <how many messages it
 * covers> <their fingerprint> [edited]", its text, ">>> end". A picture that went with one of
 * yours: ">>> picture pictures/you-….png" as its first line.
 *
 * The history window lists one persona's chats, newest first: date, title, first words; a click
 * opens the chat in the main window, ✎ (or right-click → Title…) names it, 🗑 (or right-click →
 * Delete) moves it into the trash. */
#define _GNU_SOURCE
#include "history.h"
#include "chat.h"
#include "../settings/llama.h"
#include <X11/keysym.h>
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define TITLE_CHARS 40              /* the first words shown, at most */

static void chats_dir(const Persona *p, char *out, size_t n)
{
    snprintf(out, n, "%s/chats", p->dir);
}

/* ---- writing ---- */
typedef struct {
    char *s;
    size_t len, cap;
} Buf;

static int put(Buf *b, const char *s, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 1024;
        while (b->len + n + 1 > cap)
            cap *= 2;
        char *t = realloc(b->s, cap);
        if (!t)
            return 0;
        b->s = t;
        b->cap = cap;
    }
    memcpy(b->s + b->len, s, n);
    b->len += n;
    b->s[b->len] = 0;
    return 1;
}

static void put_s(Buf *b, const char *s)
{
    put(b, s, strlen(s));
}

/* a message's text, line by line: one that begins with ">>" gets a space in front */
static void put_lines(Buf *b, const char *text)
{
    for (const char *line = text; *line;) {
        const char *eol = strchr(line, '\n');
        size_t n = eol ? (size_t) (eol - line) : strlen(line);
        if (n >= 2 && line[0] == '>' && line[1] == '>')
            put_s(b, " ");
        put(b, line, n);
        put_s(b, "\n");
        line += n + (eol ? 1 : 0);
    }
}

static const char *const TOOL_NAMES[] = { "web", "pictures", "voice" };

void tools_text(int tools, char *out, size_t n)
{
    *out = 0;
    for (int i = 0; i < 3; i++)
        if (tools & (1 << i)) {
            size_t l = strlen(out);
            snprintf(out + l, n - l, "%s%s", l ? ", " : "", TOOL_NAMES[i]);
        }
}

int tools_parse(const char *text)
{
    int t = 0;
    for (int i = 0; i < 3; i++)
        if (strstr(text, TOOL_NAMES[i]))
            t |= 1 << i;
    return t;
}

static char *read_file(const char *path);

/* a first line's value ("title:", "model:" …) among the head lines, "" none */
static void head_of(const char *text, const char *key, char *out, size_t n)
{
    *out = 0;
    size_t kl = strlen(key);
    for (const char *at = text; at && *at && strncmp(at, ">> ", 3) && strncmp(at, ">>> so far", 10);) {
        size_t k = strcspn(at, "\n");
        if (k > kl && !strncmp(at, key, kl)) {
            const char *v = at + kl;
            while (*v == ' ')
                v++;
            size_t vl = (size_t) (at + k - v);
            snprintf(out, n, "%.*s", (int) (vl < n ? vl : n - 1), v);
            sx_trim(out);
            return;
        }
        at += k + (at[k] ? 1 : 0);
    }
}

/* an older job run's title: "Shout · /storage/models/x.gguf" (the model in it): its " · …" part */
static char *old_run_part(char *title)
{
    char *dot = strstr(title, " · ");
    if (!dot)
        return NULL;
    const char *m = dot + strlen(" · ");
    size_t ml = strlen(m);
    return *m == '/' || (ml > 5 && !strcasecmp(m + ml - 5, ".gguf")) ? dot : NULL;
}

/* a chat file's title ("title:"), "" none; an older job run's without its model's path */
static void title_of(const char *text, char *out, size_t n)
{
    head_of(text, "title:", out, n);
    char *dot = old_run_part(out);
    if (dot)
        *dot = 0;
}

void history_model_name(const char *model, char *out, size_t n)
{
    static Launcher l[64];
    int nl = llama_launchers_load(l, 64);
    const char *base = strrchr(model, '/') ? strrchr(model, '/') + 1 : model;
    for (int i = 0; i < nl; i++) {
        char full[1100];
        llama_file(l[i].model, full, sizeof full);
        const char *lb = strrchr(full, '/') ? strrchr(full, '/') + 1 : full;
        if (*l[i].name && (!strcmp(full, model) || !strcmp(lb, base))) {
            snprintf(out, n, "%s", l[i].name);
            return;
        }
    }
    snprintf(out, n, "%s", base);       /* no settings file for it: the file's name, without .gguf */
    size_t bl = strlen(out);
    if (bl > 5 && !strcasecmp(out + bl - 5, ".gguf"))
        out[bl - 5] = 0;
}

/* a job's runs, by their titles: "Shout 12" (its number), "Shout", or "Shout · model" (older ones) */
static int run_number(const char *title, const char *job)
{
    size_t jl = strlen(job);
    if (strncmp(title, job, jl))
        return -1;
    const char *r = title + jl;
    if (!*r || !strncmp(r, " · ", strlen(" · ")))
        return 0;
    if (*r != ' ' || !r[1])
        return -1;
    for (const char *d = r + 1; *d; d++)
        if (*d < '0' || *d > '9')
            return -1;
    return atoi(r + 1);
}

int history_next_run(const Persona *p, const char *job)
{
    char dir[1200];
    snprintf(dir, sizeof dir, "%s/chats", p->dir);
    DIR *d = opendir(dir);
    int count = 0, most = 0;
    struct dirent *de;
    while (d && (de = readdir(d))) {
        size_t l = strlen(de->d_name);
        if (de->d_name[0] == '.' || l < 5 || strcmp(de->d_name + l - 4, ".txt"))
            continue;
        char path[1500], title[400];
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        char *text = read_file(path);
        head_of(text, "title:", title, sizeof title);
        free(text);
        int k = run_number(title, job);
        if (k >= 0)
            count++;
        if (k > most)
            most = k;
    }
    if (d)
        closedir(d);
    return (most > count ? most : count) + 1;
}

/* a title given to a chat that has no file yet: written with its first save (one per persona) */
static struct {
    char id[128], title[400];
} PENDING[16];

void history_pending_title(const char *persona_id, const char *title)
{
    int free_at = -1;
    for (int i = 0; i < 16; i++) {
        if (!strcmp(PENDING[i].id, persona_id)) {
            snprintf(PENDING[i].title, sizeof PENDING[i].title, "%s", title ? title : "");
            return;
        }
        if (!*PENDING[i].id && free_at < 0)
            free_at = i;
    }
    if (free_at >= 0 && title && *title) {
        snprintf(PENDING[free_at].id, sizeof PENDING[free_at].id, "%s", persona_id);
        snprintf(PENDING[free_at].title, sizeof PENDING[free_at].title, "%s", title);
    }
}

const char *history_pending(const char *persona_id)
{
    for (int i = 0; i < 16; i++)
        if (!strcmp(PENDING[i].id, persona_id))
            return PENDING[i].title;
    return "";
}

int history_save(const Persona *p, char file[CHAT_FILE], SxWidget *chat, int tools)
{
    Buf b = { 0 };
    int any = 0;
    if (!*file && *history_pending(p->id)) {      /* a new one, named before it had a file */
        put_s(&b, "title: ");
        put_s(&b, history_pending(p->id));
        put_s(&b, "\n");
    }
    if (*file) {                        /* a title it was given stays */
        char path[1300], title[400];
        snprintf(path, sizeof path, "%s/chats/%s", p->dir, file);
        char *old = read_file(path);
        head_of(old, "title:", title, sizeof title);
        char model[300];
        head_of(old, "model:", model, sizeof model);
        free(old);
        if (*title) {
            put_s(&b, "title: ");
            put_s(&b, title);
            put_s(&b, "\n");
        }
        if (*model) {                   /* a job run's model stays with it */
            put_s(&b, "model: ");
            put_s(&b, model);
            put_s(&b, "\n");
        }
    }
    static const char *const LEN[] = { "", "short", "medium", "long" }, *const STY[] = { "", "factual", "creative", "story" };
    int head = 0;
    if (tools & 7) {
        char t[64];
        tools_text(tools & 7, t, sizeof t);
        put_s(&b, "tools: ");
        put_s(&b, t);
        put_s(&b, "\n");
        head = 1;
    }
    if (tools & CHAT_THINK_SET) {
        put_s(&b, tools & CHAT_THINK_ON ? "thinking: on\n" : "thinking: off\n");
        head = 1;
    }
    if (CHAT_LENGTH(tools)) {
        put_s(&b, "length: ");
        put_s(&b, LEN[CHAT_LENGTH(tools)]);
        put_s(&b, "\n");
        head = 1;
    }
    if (CHAT_STYLE(tools)) {
        put_s(&b, "style: ");
        put_s(&b, STY[CHAT_STYLE(tools)]);
        put_s(&b, "\n");
        head = 1;
    }
    if (head || b.len)
        put_s(&b, "\n");
    int covered, edited;
    const char *digest, *sum = chat_summary(chat, &covered, &digest, &edited);
    if (sum) {
        char line[120];
        snprintf(line, sizeof line, ">>> so far %d %s%s\n", covered, digest, edited ? " edited" : "");
        put_s(&b, line);
        put_lines(&b, sum);
        put_s(&b, ">>> end\n\n");
    }
    for (int i = 0; i < chat_count(chat); i++) {
        int who = chat_who(chat, i);
        const char *text = chat_text(chat, i);
        const char *pic = who == CHAT_YOU ? chat_picture(chat, i) : NULL;
        if (who == CHAT_NOTE || who == CHAT_INFO ||
            (!*text && !pic && !(who == CHAT_MODEL && *chat_think(chat, i))))     /* thinking alone is kept */
            continue;
        put_s(&b, any ? "\n>> " : ">> ");
        put_s(&b, who == CHAT_YOU ? "you" : who == CHAT_PICTURE ? "picture" : p->name);
        put_s(&b, "\n");
        if (pic) {
            put_s(&b, ">>> picture ");
            put_s(&b, pic);
            put_s(&b, "\n");
        }
        const char *think = who == CHAT_MODEL ? chat_think(chat, i) : "";
        if (*think) {
            put_s(&b, ">>> thinking\n");
            put_lines(&b, think);
            put_s(&b, ">>> answer\n");
        }
        put_lines(&b, text);
        any = 1;
    }
    if (!any) {                     /* nothing said yet: no file */
        free(b.s);
        return 0;
    }
    int fresh = !*file;
    if (fresh) {                    /* a new chat: named by when it began */
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        strftime(file, CHAT_FILE, "%Y-%m-%d-%H%M%S.txt", &tm);
    }
    char path[1300];
    snprintf(path, sizeof path, "%s/chats/%s", p->dir, file);
    int err = b.s ? text_write(path, b.s) : ENOMEM;
    free(b.s);
    if (fresh && !err)              /* its title is in its file now */
        history_pending_title(p->id, "");
    return err;
}

/* ---- reading ---- */
static char *read_file(const char *path)
{
    FILE *f = fopen(path, "re");
    if (!f)
        return NULL;
    char *s = NULL;
    size_t n = 0;
    ssize_t got = getdelim(&s, &n, '\0', f);
    fclose(f);
    if (got < 0) {
        free(s);
        return strdup("");
    }
    return s;
}

static char *trimmed(Buf *b)
{
    while (b->len && b->s[b->len - 1] == '\n')
        b->s[--b->len] = 0;
    return b->s;
}

/* each message: who (CHAT_YOU / CHAT_MODEL), its text and an answer's thinking (malloc'd, NULL
 * none; cb frees them), to cb */
static void each_message(const char *text, void (*cb)(int who, char *msg, char *think, char *pic, void *data),
                         void *data)
{
    int who = -1;
    Buf msg = { 0 }, think = { 0 }, *into = &msg;
    char *pic = NULL;
    for (const char *at = text;;) {
        int end = !*at;
        const char *eol = end ? NULL : strchr(at, '\n');
        size_t n = end ? 0 : eol ? (size_t) (eol - at) : strlen(at);
        if (end || (n >= 3 && !strncmp(at, ">> ", 3))) {
            if (who >= 0) {         /* the one before is complete: its trailing empty lines go */
                char *m = trimmed(&msg);
                cb(who, m ? m : strdup(""), trimmed(&think), pic, data);
                msg = think = (Buf) { 0 };
                pic = NULL;
            }
            into = &msg;
            if (end)
                break;
            char name[200];
            snprintf(name, sizeof name, "%.*s", (int) (n - 3 < sizeof name ? n - 3 : sizeof name - 1), at + 3);
            sx_trim(name);
            who = !strcmp(name, "you") ? CHAT_YOU : !strcmp(name, "picture") ? CHAT_PICTURE : CHAT_MODEL;
        } else if (who == CHAT_YOU && n > 12 && !strncmp(at, ">>> picture ", 12)) {
            free(pic);
            pic = strndup(at + 12, n - 12);
        } else if (who == CHAT_MODEL && n == 12 && !strncmp(at, ">>> thinking", 12)) {
            into = &think;
        } else if (who == CHAT_MODEL && n == 10 && !strncmp(at, ">>> answer", 10)) {
            into = &msg;
        } else if (who >= 0) {
            const char *line = at;
            size_t k = n;
            if (k >= 3 && line[0] == ' ' && line[1] == '>' && line[2] == '>') {      /* saved with a space */
                line++;
                k--;
            }
            put(into, line, k);
            put(into, "\n", 1);
        }
        at += n + (eol ? 1 : 0);
    }
    free(msg.s);
    free(think.s);
    free(pic);
}

static void add_to_chat(int who, char *msg, char *think, char *pic, void *data)
{
    int i = chat_add(data, who, msg);
    if (think && *think)
        chat_think_set(data, i, think);
    if (pic && *pic)
        chat_set_picture(data, i, pic);
    free(msg);
    free(think);
    free(pic);
}

int history_load(const Persona *p, const char *file, SxWidget *chat, int *tools)
{
    char path[1300];
    snprintf(path, sizeof path, "%s/chats/%s", p->dir, file);
    char *text = read_file(path);
    if (!text)
        return errno ? errno : ENOENT;
    if (tools) {                    /* the head lines, up to the first message */
        *tools = 0;
        for (const char *at = text; *at && strncmp(at, ">> ", 3) && strncmp(at, ">>> so far", 10);) {
            size_t n = strcspn(at, "\n");
            char line[160];
            snprintf(line, sizeof line, "%.*s", (int) (n < sizeof line ? n : sizeof line - 1), at);
            if (!strncmp(line, "tools:", 6))
                *tools |= tools_parse(line + 6);
            else if (!strncmp(line, "thinking:", 9))
                *tools |= CHAT_THINK_SET | (strstr(line + 9, "on") ? CHAT_THINK_ON : 0);
            else if (!strncmp(line, "length:", 7))
                *tools = CHAT_WITH_LENGTH(*tools, strstr(line, "short") ? 1 : strstr(line, "medium") ? 2 :
                                                  strstr(line, "long") ? 3 : 0);
            else if (!strncmp(line, "style:", 6))
                *tools = CHAT_WITH_STYLE(*tools, strstr(line, "factual") ? 1 : strstr(line, "creative") ? 2 :
                                                 strstr(line, "story") ? 3 : 0);
            at += n + (at[n] ? 1 : 0);
        }
    }
    chat_clear(chat);
    char model[300], raw[400];
    head_of(text, "model:", model, sizeof model);
    head_of(text, "title:", raw, sizeof raw);
    char *old = old_run_part(raw);
    if (!*model && old)                 /* an older run: its model was in the title */
        history_model_name(old + strlen(" · "), model, sizeof model);
    if (*model) {
        char note[400];
        snprintf(note, sizeof note, _("Answered by %s"), model);
        chat_add(chat, CHAT_INFO, note);
    }
    each_message(text, add_to_chat, chat);
    const char *sf = !strncmp(text, ">>> so far ", 11) ? text : strstr(text, "\n>>> so far ");
    if (sf) {                       /* the summary, before the messages */
        sf += *sf == '\n';
        int covered = 0;
        char digest[40] = "", rest[40] = "";
        sscanf(sf + 11, "%d %39s %39[^\n]", &covered, digest, rest);
        const char *at = strchr(sf, '\n');
        Buf sum = { 0 };
        while (at && *++at && strncmp(at, ">>> end", 7)) {
            size_t n = strcspn(at, "\n");
            const char *line = at;
            size_t k = n;
            if (k >= 3 && line[0] == ' ' && line[1] == '>' && line[2] == '>') {
                line++;
                k--;
            }
            put(&sum, line, k);
            put(&sum, "\n", 1);
            at += n;
            if (!*at)
                break;
        }
        char *t = trimmed(&sum);
        chat_summary_set(chat, t, covered, digest, !strcmp(rest, "edited"));
        free(sum.s);
    }
    free(text);
    chat_to_end(chat);
    return 0;
}

/* the first words you said, short */
typedef struct {
    char title[TITLE_CHARS * 4 + 8];
} First;

static void first_words(int who, char *msg, char *think, char *pic, void *data)
{
    free(think);
    free(pic);
    First *f = data;
    if (who == CHAT_YOU && !*f->title) {
        size_t n = strcspn(msg, "\n"), k = 0;
        int chars = 0;
        while (k < n && chars < TITLE_CHARS) {          /* whole characters (UTF-8) */
            k++;
            while (k < n && ((unsigned char) msg[k] & 0xc0) == 0x80)
                k++;
            chars++;
        }
        snprintf(f->title, sizeof f->title, "%.*s%s", (int) k, msg, k < n ? "…" : "");
    }
    free(msg);
}

/* ---- a job's runs: its chats (titled "<job> · <model>", or older: its task as your message) ---- */
typedef struct {
    const char *task;
    int yours, match;
    char answer[200];
} RunCheck;

static void run_check(int who, char *msg, char *think, char *pic, void *data)
{
    RunCheck *r = data;
    free(think);
    free(pic);
    if (who == CHAT_YOU && !r->yours++) {
        char *a = strdup(msg ? msg : ""), *b = strdup(r->task ? r->task : "");
        if (a && b)
            r->match = !strcmp(sx_trim(a), sx_trim(b));
        free(a);
        free(b);
    } else if (who == CHAT_MODEL && !*r->answer) {
        size_t k = 0;                   /* its first words, on one line */
        for (const char *m = msg; m && *m && k < 120; m++)
            if (*m != '*')
                r->answer[k++] = *m == '\n' ? ' ' : *m;
        while (k && ((unsigned char) r->answer[k - 1] & 0xc0) == 0x80)
            k--;
        if (k && (unsigned char) r->answer[k - 1] >= 0xc0)
            k--;
        r->answer[k] = 0;
        if (msg && strlen(msg) > k)
            snprintf(r->answer + k, sizeof r->answer - k, "…");
    }
    free(msg);
}

static int name_cmp_desc(const void *a, const void *b)
{
    return strcmp(*(char *const *) b, *(char *const *) a);
}

int history_runs(const Persona *p, const char *job, const char *task, char (*files)[CHAT_FILE], char (*lines)[300],
                 int max)
{
    char dir[1200];
    chats_dir(p, dir, sizeof dir);
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    char **names = NULL;
    int nn = 0, cap = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        size_t l = strlen(de->d_name);
        if (de->d_name[0] == '.' || l < 5 || l >= CHAT_FILE || strcmp(de->d_name + l - 4, ".txt"))
            continue;
        if (nn == cap) {
            char **t = realloc(names, sizeof *t * (size_t) (cap = cap ? cap * 2 : 64));
            if (!t)
                break;
            names = t;
        }
        names[nn++] = strdup(de->d_name);
    }
    closedir(d);
    if (nn)
        qsort(names, (size_t) nn, sizeof *names, name_cmp_desc);
    int k = 0;
    for (int i = 0; i < nn; i++) {
        if (k < max && names[i]) {
            char path[1400], title[400];
            snprintf(path, sizeof path, "%s/%s", dir, names[i]);
            char *text = read_file(path);
            head_of(text, "title:", title, sizeof title);
            RunCheck r = { task, 0, 0, "" };
            if (text)
                each_message(text, run_check, &r);
            if (run_number(title, job) >= 0 || r.match) {
                snprintf(files[k], CHAT_FILE, "%s", names[i]);
                int y, mo, da, h = 0, mi = 0;
                char when[64] = "";
                if (sscanf(names[i], "%4d-%2d-%2d-%2d%2d", &y, &mo, &da, &h, &mi) == 5) {
                    struct tm tm = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = da, .tm_hour = h, .tm_min = mi };
                    strftime(when, sizeof when, "%x %H:%M", &tm);
                }
                snprintf(lines[k], 300, "%s\t%s", *when ? when : names[i], *r.answer ? r.answer : "…");
                k++;
            }
            free(text);
        }
        free(names[i]);
    }
    free(names);
    return k;
}

/* ---- the window ---- */
typedef struct {
    char file[CHAT_FILE];
    char line[TITLE_CHARS * 4 + 480];
    char name[400], first[TITLE_CHARS * 4 + 8], date[64];
    int old_run, nth;                   /* "Shout · model": numbered in the list (nth) */
} Entry;

static struct {
    SxApp *app;
    SxWindow *win;
    SxWidget *list, *empty;
    Persona p;                      /* a copy: id, dir, name (prompt and other not used) */
    Entry *e;
    int n;
    const char **lines;
    void (*chosen)(const char *id, const char *file);
    int menu_row;
} H;
static void (*DELETED)(const char *id, const char *file);     /* history_on_deleted */

static int newest_first(const void *a, const void *b)
{
    return strcmp(((const Entry *) b)->file, ((const Entry *) a)->file);
}

static void fill(void)
{
    free(H.e);
    free(H.lines);
    H.e = NULL;
    H.lines = NULL;
    H.n = 0;
    char dir[1200];
    chats_dir(&H.p, dir, sizeof dir);
    DIR *d = opendir(dir);
    struct dirent *de;
    int cap = 0;
    while (d && (de = readdir(d))) {
        size_t l = strlen(de->d_name);
        if (de->d_name[0] == '.' || l < 5 || l >= CHAT_FILE || strcmp(de->d_name + l - 4, ".txt"))
            continue;
        if (H.n == cap) {
            Entry *t = realloc(H.e, sizeof *t * (size_t) (cap = cap ? cap * 2 : 32));
            if (!t)
                break;
            H.e = t;
        }
        Entry *e = &H.e[H.n++];
        memcpy(e->file, de->d_name, l + 1);     /* fits: l < CHAT_FILE, checked above */
    }
    if (d)
        closedir(d);
    if (H.n)
        qsort(H.e, (size_t) H.n, sizeof *H.e, newest_first);
    H.lines = calloc((size_t) (H.n ? H.n : 1), sizeof *H.lines);
    for (int i = 0; i < H.n && H.lines; i++) {
        Entry *e = &H.e[i];
        /* the date from the name (2026-12-01-…), shown the way your language writes it */
        char date[64] = "";
        struct tm tm = { 0 };
        if (sscanf(e->file, "%4d-%2d-%2d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday) == 3) {
            tm.tm_year -= 1900;
            tm.tm_mon -= 1;
            strftime(date, sizeof date, "%x", &tm);
        }
        First f = { "" };
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", dir, e->file);
        char *text = read_file(path);
        if (text)
            each_message(text, first_words, &f);
        char named[400] = "", raw[400];
        title_of(text, named, sizeof named);
        head_of(text, "title:", raw, sizeof raw);
        e->old_run = old_run_part(raw) != NULL;
        free(text);
        snprintf(e->name, sizeof e->name, "%s", named);
        snprintf(e->first, sizeof e->first, "%s", *f.title ? f.title : "…");
        snprintf(e->date, sizeof e->date, "%s", *date ? date : e->file);
    }
    /* older job runs (no number yet): numbered by date, the oldest 1, for the list only */
    for (int i = 0; i < H.n; i++)
        H.e[i].nth = 0;
    for (int i = H.n - 1; i >= 0; i--)  /* counted first, on the names as they are */
        if (H.e[i].old_run) {
            H.e[i].nth = 1;
            for (int k = H.n - 1; k > i; k--)
                H.e[i].nth += H.e[k].old_run && !strcmp(H.e[k].name, H.e[i].name);
        }
    for (int i = H.n - 1; i >= 0 && H.lines; i--) {
        Entry *e = &H.e[i];
        if (e->old_run) {
            int nth = e->nth;
            char numbered[400];
            snprintf(numbered, sizeof numbered, "%.380s %d", e->name, nth);
            snprintf(e->name, sizeof e->name, "%s", numbered);
        }
        snprintf(e->line, sizeof e->line, "%s\t%s\t%s", e->date, e->name, e->first);
        H.lines[i] = e->line;
    }
    sx_list_set_items(H.list, H.lines, H.n, -1);
    static const char *const ICONS[] = { "document-edit", "edit-delete" };
    const char *tips[] = { _("Title…"), _("Delete (into the trash)") };
    for (int i = 0; i < H.n; i++)
        sx_list_row_actions(H.list, i, ICONS, tips, 2);
    sx_widget_show(H.empty, H.n == 0);
}

static void picked(SxWidget *w, void *d)
{
    (void) d;
    int i = sx_list_get(w);
    if (i < 0 || i >= H.n || !H.chosen)
        return;
    char id[128], file[CHAT_FILE];
    snprintf(id, sizeof id, "%s", H.p.id);
    snprintf(file, sizeof file, "%s", H.e[i].file);
    void (*chosen)(const char *, const char *) = H.chosen;
    history_window_close();
    chosen(id, file);
}

int history_trash(const Persona *p, const char *file)
{
    if (!file || !*file || strchr(file, '/'))
        return -1;
    char path[1400], dir[1200];
    chats_dir(p, dir, sizeof dir);
    snprintf(path, sizeof path, "%s/%s", dir, file);
    return sx_trash(path);
}

void history_on_deleted(void (*cb)(const char *id, const char *file))
{
    DELETED = cb;
}

static void delete_row(int row)         /* into the trash, no question: it can come back from there */
{
    if (row < 0 || row >= H.n)
        return;
    char file[CHAT_FILE];
    snprintf(file, sizeof file, "%s", H.e[row].file);
    if (history_trash(&H.p, file) == 0 && DELETED)
        DELETED(H.p.id, file);
    fill();
    sx_window_relayout(H.win);
}

static void menu_delete(SxMenu *m, int item, void *d)
{
    (void) m;
    (void) item;
    (void) d;
    delete_row(H.menu_row);
}

/* a title into a chat's file: its "title:" line first (none: gone), the rest as it was; 0 done */
static int set_title(const char *path, const char *title)
{
    char *old = read_file(path);
    if (!old)
        return -1;
    Buf b = { 0 };
    if (*title) {
        put_s(&b, "title: ");
        put_s(&b, title);
        put_s(&b, "\n");
    }
    const char *at = old;
    while (*at && strncmp(at, ">> ", 3) && strncmp(at, ">>> so far", 10)) {  /* the first lines */
        size_t k = strcspn(at, "\n");
        if (k && !(k >= 6 && !strncmp(at, "title:", 6))) {
            put(&b, at, k);
            put(&b, "\n", 1);
        }
        at += k + (at[k] ? 1 : 0);
    }
    if (b.len)                          /* an empty line after the first lines */
        put_s(&b, "\n");
    put_s(&b, at);
    char tmp[1500];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "we");
    int ok = f && b.s && fputs(b.s, f) >= 0;
    if (f && fclose(f))
        ok = 0;
    if (ok)
        ok = rename(tmp, path) == 0;
    else
        unlink(tmp);
    free(b.s);
    free(old);
    return ok ? 0 : -1;
}

int history_set_title(const Persona *p, const char *file, const char *title)
{
    char path[1300];
    snprintf(path, sizeof path, "%s/chats/%s", p->dir, file);
    return set_title(path, title ? title : "");
}

void history_title(const Persona *p, const char *file, char *out, size_t n)
{
    char path[1300];
    snprintf(path, sizeof path, "%s/chats/%s", p->dir, file);
    char *text = read_file(path);
    title_of(text, out, n);
    free(text);
}

static void title_answer(int button, const char *text, void *d)
{
    int row = (int) (intptr_t) d;
    if (button != 1 || !H.win || row < 0 || row >= H.n)
        return;
    char title[400], path[1400], dir[1200];
    snprintf(title, sizeof title, "%s", text ? text : "");
    for (char *c = title; *c; c++)
        if (*c == '\n' || *c == '\t')
            *c = ' ';
    sx_trim(title);
    chats_dir(&H.p, dir, sizeof dir);
    snprintf(path, sizeof path, "%s/%s", dir, H.e[row].file);
    set_title(path, title);
    fill();
}

static void ask_title(int row)
{
    if (row < 0 || row >= H.n)
        return;
    char path[1400], dir[1200], now[400] = "";
    chats_dir(&H.p, dir, sizeof dir);
    snprintf(path, sizeof path, "%s/%s", dir, H.e[row].file);
    char *text = read_file(path);
    title_of(text, now, sizeof now);
    free(text);
    static const char *const B[] = { N_("Cancel"), N_("Save") };
    const char *b[2] = { _(B[0]), _(B[1]) };
    sx_ask_text(H.app, H.win, _("Title"), _("A title for this chat (empty: none):"), now, -1, b, 2, title_answer,
                (void *) (intptr_t) row);
}

static void menu_title(SxMenu *m, int item, void *d)
{
    (void) m;
    (void) item;
    (void) d;
    ask_title(H.menu_row);
}

static void row_action(SxWidget *w, int row, int action, void *d)
{
    (void) w;
    (void) d;
    if (action == 1)
        delete_row(row);
    else
        ask_title(row);
}

static void menu_done(SxMenu *m, void *d)
{
    (void) d;
    sx_menu_free(m);
}

static void list_menu(SxWidget *w, int row, void *d)
{
    (void) w;
    (void) d;
    if (row < 0 || row >= H.n)
        return;
    H.menu_row = row;
    SxMenu *m = sx_menu_new(H.app);
    sx_menu_add(m, _("Title…"), menu_title, NULL);
    sx_menu_add(m, _("Delete"), menu_delete, NULL);
    sx_menu_on_done(m, menu_done, NULL);
    sx_menu_popup_at_pointer(m, 1);
}

static int on_key(SxWindow *w, KeySym ks, unsigned state, void *d)
{
    (void) state;
    (void) d;
    if (ks == XK_Escape) {
        sx_window_close(w);
        return 1;
    }
    return 0;
}

static void layout(SxWindow *w, void *d)
{
    (void) d;
    if (!H.list)
        return;
    int p = sx_px(w->app, w->app->theme.padding > 0 ? w->app->theme.padding : 8), ew, eh;
    sx_widget_place(H.list, p, p, w->w - 2 * p, w->h - 2 * p);
    sx_widget_size(H.empty, &ew, &eh);
    sx_widget_place(H.empty, p, p, w->w - 2 * p, eh);
}

static void paint(SxWindow *w, SxCanvas *c, void *d)
{
    (void) d;
    sx_fill(c, &w->app->theme.bg, 0, 0, w->w, w->h);
}

static void destroyed(SxWindow *w, void *d)
{
    (void) w;
    (void) d;
    free(H.e);
    free(H.lines);
    H.e = NULL;
    H.lines = NULL;
    H.n = 0;
    H.win = NULL;
    H.list = H.empty = NULL;
}

void history_window_close(void)
{
    if (H.win)
        sx_window_close(H.win);
}

void history_window(SxApp *app, const Persona *p, void (*chosen)(const char *id, const char *file))
{
    if (H.win && !strcmp(H.p.id, p->id)) {      /* already open for it: read anew, to the front */
        fill();
        sx_window_present(H.win);
        return;
    }
    history_window_close();
    H.app = app;
    memset(&H.p, 0, sizeof H.p);
    snprintf(H.p.id, sizeof H.p.id, "%s", p->id);
    snprintf(H.p.dir, sizeof H.p.dir, "%s", p->dir);
    snprintf(H.p.name, sizeof H.p.name, "%s", p->name);
    H.chosen = chosen;
    char title[300];
    /* TRANSLATORS: the window with a persona's saved chats; its name */
    snprintf(title, sizeof title, _("Chats with %s"), p->name);
    H.list = NULL;
    H.win = sx_window_new_named(app, "history", title, 760, 600, 300, 240, paint, layout, NULL);
    H.win->on_key = on_key;
    H.win->on_destroy = destroyed;
    static const char *const NONE[] = { "" };
    H.list = sx_list_new(H.win, NONE, 0, -1);
    sx_widget_on_change(H.list, picked, NULL);
    sx_list_on_menu(H.list, list_menu, NULL);
    sx_list_on_action(H.list, row_action, NULL);
    H.empty = sx_label_new(H.win, _("Empty"), SX_LABEL_DIM);
    fill();
    sx_window_relayout(H.win);
}
