/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A persona's jobs: tasks it does on its own, plain text in its folder, jobs/<id>.txt:
 *
 *   name: News digest
 *   when: daily 07:00        or: weekly mon 07:00 · hourly · every 30 (minutes) · once 2026-12-02 07:00
 *   paused: no
 *   tools: web               what it may use (web, pictures, voice; none: no line)
 *   model: gemma4-heretic    the model it starts when none runs (none: the persona's); one that runs
 *                            already is used as it is, never stopped for a job
 *                            an empty line, then
 *   What to do, in words …   (the task: yours to write)
 *
 * and how it went in jobs/<id>.state (last-run, last-result, last-error).
 *
 * cron runs them: one line per job that isn't paused in your crontab, each ending in "# aicove";
 * every other line of yours stays exactly as it is. A run (aicove --job persona/job) needs no
 * window: it uses the model that answers; when none does, it starts the persona's model the way
 * slynxsys does (its llama.c), and the idle stop ends it later. The answer becomes a chat of its
 * own in the persona's chats/ (your task, its answer), so it shows in the chats window. A job that
 * runs once is paused after it ran. */
#define _GNU_SOURCE
#include "jobs.h"
#include "notice.h"
#include "aitools.h"
#include "knowledge.h"
#include "files.h"
#include "machines.h"
#include "longchat.h"
#include "history.h"
#include "stream.h"
#include "never.h"
#include "../settings/llama.h"
#include <ctype.h>
#include <dirent.h>
#include <stdarg.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *const DAYS[] = { "sun", "mon", "tue", "wed", "thu", "fri", "sat" };
#define MARK "# aicove"

/* ---- small things ---- */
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

typedef struct {
    char *s;
    size_t len, cap;
} Buf;

static void put(Buf *b, const char *s)
{
    size_t n = strlen(s);
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 512;
        while (b->len + n + 1 > cap)
            cap *= 2;
        char *t = realloc(b->s, cap);
        if (!t)
            return;
        b->s = t;
        b->cap = cap;
    }
    memcpy(b->s + b->len, s, n + 1);
    b->len += n;
}

static void putf(Buf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void putf(Buf *b, const char *fmt, ...)
{
    char line[1200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    put(b, line);
}

static void jobs_dir(const Persona *p, char *out, size_t n)
{
    snprintf(out, n, "%s/jobs", p->dir);
}

/* ---- reading ---- */
static void parse_when(Job *j, const char *v)
{
    char w[32] = "", a[32] = "", b[32] = "";
    sscanf(v, "%31s %31s %31s", w, a, b);
    j->when = WHEN_DAILY;
    j->hour = 7;
    j->minute = 0;
    j->every = 30;
    if (!strcasecmp(w, "hourly")) {
        j->when = WHEN_HOURLY;
    } else if (!strcasecmp(w, "every")) {
        j->when = WHEN_EVERY;
        j->every = atoi(a) > 0 ? atoi(a) : 30;
    } else if (!strcasecmp(w, "weekly")) {
        j->when = WHEN_WEEKLY;
        for (int d = 0; d < 7; d++)
            if (!strncasecmp(a, DAYS[d], 3))
                j->weekday = d;
        sscanf(b, "%d:%d", &j->hour, &j->minute);
    } else if (!strcasecmp(w, "once")) {
        j->when = WHEN_ONCE;
        sscanf(a, "%d-%d-%d", &j->year, &j->month, &j->day);
        sscanf(b, "%d:%d", &j->hour, &j->minute);
    } else {
        sscanf(a, "%d:%d", &j->hour, &j->minute);
    }
    if (j->hour < 0 || j->hour > 23)
        j->hour = 7;
    if (j->minute < 0 || j->minute > 59)
        j->minute = 0;
}

static void read_state(const Persona *p, Job *j)
{
    char path[1300];
    snprintf(path, sizeof path, "%s/jobs/%s.state", p->dir, j->id);
    char *text = read_file(path);
    if (!text)
        return;
    for (char *save = NULL, *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *colon = strchr(line, ':');
        if (!colon)
            continue;
        *colon = 0;
        char *v = sx_trim(colon + 1);
        if (!strcmp(line, "last-run"))
            j->last_run = (time_t) atoll(v);
        else if (!strcmp(line, "last-result"))
            snprintf(j->last_result, sizeof j->last_result, "%s", v);
        else if (!strcmp(line, "last-error"))
            snprintf(j->last_error, sizeof j->last_error, "%s", v);
    }
    free(text);
}

int job_load(const Persona *p, const char *id, Job *j)
{
    memset(j, 0, sizeof *j);
    char path[1300];
    snprintf(path, sizeof path, "%s/jobs/%s.txt", p->dir, id);
    char *text = read_file(path);
    if (!text)
        return 0;
    snprintf(j->id, sizeof j->id, "%s", id);
    snprintf(j->name, sizeof j->name, "%s", id);
    parse_when(j, "daily 07:00");
    Buf other = { 0 };
    const char *at = text;
    while (*at) {                   /* the head: up to the first empty line */
        const char *eol = strchr(at, '\n');
        size_t len = eol ? (size_t) (eol - at) : strlen(at);
        char line[600];
        snprintf(line, sizeof line, "%.*s", (int) (len < sizeof line ? len : sizeof line - 1), at);
        at = eol ? eol + 1 : at + len;
        char raw[600];
        snprintf(raw, sizeof raw, "%s", line);
        sx_trim(line);
        if (!*line)
            break;
        char *colon = strchr(line, ':');
        int used = 0;
        if (colon) {
            *colon = 0;
            char *k = sx_trim(line), *v = sx_trim(colon + 1);
            for (char *c = k; *c; c++)
                *c = (char) tolower((unsigned char) *c);
            if (!strcmp(k, "name"))
                snprintf(j->name, sizeof j->name, "%s", v), used = 1;
            else if (!strcmp(k, "when"))
                parse_when(j, v), used = 1;
            else if (!strcmp(k, "paused"))
                j->paused = !strcasecmp(v, "yes") || !strcasecmp(v, "on"), used = 1;
            else if (!strcmp(k, "tools"))
                j->tools = tools_parse(v), used = 1;
            else if (!strcmp(k, "model"))
                snprintf(j->model, sizeof j->model, "%s", v), used = 1;
        }
        if (!used) {
            put(&other, sx_trim(raw));
            put(&other, "\n");
        }
    }
    j->task = strdup(at);
    if (j->task)
        sx_trim(j->task);
    j->other = other.s ? other.s : strdup("");
    free(text);
    if (!j->task || !j->other) {
        job_free(j);
        return 0;
    }
    read_state(p, j);
    return 1;
}

static int by_name(const void *a, const void *b)
{
    return strcasecmp(((const Job *) a)->name, ((const Job *) b)->name);
}

int jobs_load(const Persona *p, Job **out)
{
    *out = NULL;
    char dir[1200];
    jobs_dir(p, dir, sizeof dir);
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    int n = 0, cap = 0;
    Job *v = NULL;
    struct dirent *e;
    while ((e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (e->d_name[0] == '.' || l < 5 || l - 4 >= sizeof v->id || strcmp(e->d_name + l - 4, ".txt"))
            continue;
        if (n == cap) {
            Job *t = realloc(v, sizeof *v * (size_t) (cap = cap ? cap * 2 : 8));
            if (!t)
                break;
            v = t;
        }
        char id[96];
        snprintf(id, sizeof id, "%.*s", (int) (l - 4), e->d_name);
        if (job_load(p, id, &v[n]))
            n++;
    }
    closedir(d);
    if (n)
        qsort(v, (size_t) n, sizeof *v, by_name);
    *out = v;
    return n;
}

void job_free(Job *j)
{
    free(j->task);
    free(j->other);
    j->task = j->other = NULL;
}

void jobs_free(Job *j, int n)
{
    for (int i = 0; i < n; i++)
        job_free(&j[i]);
    free(j);
}

/* ---- writing ---- */
static void when_line(const Job *j, char *out, size_t n)
{
    switch (j->when) {
    case WHEN_WEEKLY: snprintf(out, n, "weekly %s %02d:%02d", DAYS[j->weekday % 7], j->hour, j->minute); break;
    case WHEN_HOURLY: snprintf(out, n, "hourly"); break;
    case WHEN_EVERY: snprintf(out, n, "every %d", j->every); break;
    case WHEN_ONCE: snprintf(out, n, "once %04d-%02d-%02d %02d:%02d", j->year, j->month, j->day, j->hour, j->minute); break;
    default: snprintf(out, n, "daily %02d:%02d", j->hour, j->minute); break;
    }
}

/* a file name from a name: small letters, digits and -, unique in jobs/ */
static void new_id(const Persona *p, const char *name, char *id, size_t n)
{
    char base[64];
    size_t k = 0;
    int dash = 0;
    for (const unsigned char *s = (const unsigned char *) name; *s && k < sizeof base - 5; s++) {
        if (isalnum(*s) || *s >= 0x80) {
            if (dash && k)
                base[k++] = '-';
            base[k++] = (char) tolower(*s);
            dash = 0;
        } else {
            dash = 1;
        }
    }
    base[k] = 0;
    if (!*base)
        snprintf(base, sizeof base, "job");
    for (int i = 1; i < 1000; i++) {
        char path[1400];
        if (i == 1)
            snprintf(id, n, "%s", base);
        else
            snprintf(id, n, "%s-%d", base, i);
        snprintf(path, sizeof path, "%s/jobs/%s.txt", p->dir, id);
        if (access(path, F_OK) != 0)
            return;
    }
}

int job_save(const Persona *p, Job *j)
{
    if (!*j->id)
        new_id(p, j->name, j->id, sizeof j->id);
    char when[80];
    when_line(j, when, sizeof when);
    Buf b = { 0 };
    putf(&b, "name: %s\nwhen: %s\npaused: %s\n", j->name, when, j->paused ? "yes" : "no");
    if (j->tools) {
        char t[64];
        tools_text(j->tools, t, sizeof t);
        putf(&b, "tools: %s\n", t);
    }
    if (*j->model)
        putf(&b, "model: %s\n", j->model);
    put(&b, j->other ? j->other : "");
    put(&b, "\n");
    put(&b, j->task ? j->task : "");
    if (j->task && *j->task)
        put(&b, "\n");
    char path[1300];
    snprintf(path, sizeof path, "%s/jobs/%s.txt", p->dir, j->id);
    int err = b.s ? text_write(path, b.s) : ENOMEM;
    free(b.s);
    return err;
}

static int save_state(const Persona *p, const Job *j)
{
    char path[1300], text[1000];
    snprintf(path, sizeof path, "%s/jobs/%s.state", p->dir, j->id);
    snprintf(text, sizeof text, "last-run: %lld\nlast-result: %s\nlast-error: %s\n", (long long) j->last_run,
             j->last_result, j->last_error);
    return text_write(path, text);
}

int job_trash(const Persona *p, const Job *j)
{
    char path[1300];
    snprintf(path, sizeof path, "%s/jobs/%s.txt", p->dir, j->id);
    int err = sx_trash(path);
    snprintf(path, sizeof path, "%s/jobs/%s.state", p->dir, j->id);
    unlink(path);
    return err;
}

/* ---- when ---- */
void job_when_text(const Job *j, char *out, size_t n)
{
    static const char *const DAY_N[] = { N_("Sundays"), N_("Mondays"), N_("Tuesdays"), N_("Wednesdays"),
                                         N_("Thursdays"), N_("Fridays"), N_("Saturdays") };
    switch (j->when) {
    case WHEN_WEEKLY:
        /* TRANSLATORS: Mondays at 07:00 */
        snprintf(out, n, _("%s at %02d:%02d"), _(DAY_N[j->weekday % 7]), j->hour, j->minute);
        break;
    case WHEN_HOURLY: snprintf(out, n, "%s", _("hourly")); break;
    case WHEN_EVERY:
        if (j->every >= 60 && j->every % 60 == 0)
            snprintf(out, n, _("every %d h"), j->every / 60);
        else
            snprintf(out, n, _("every %d min"), j->every);
        break;
    case WHEN_ONCE:
        snprintf(out, n, _("once, %04d-%02d-%02d %02d:%02d"), j->year, j->month, j->day, j->hour, j->minute);
        break;
    default: snprintf(out, n, _("daily at %02d:%02d"), j->hour, j->minute); break;
    }
}

time_t job_next(const Job *j, time_t now)
{
    if (j->paused)
        return 0;
    struct tm t;
    localtime_r(&now, &t);
    t.tm_sec = 0;
    t.tm_isdst = -1;
    switch (j->when) {
    case WHEN_HOURLY:
        t.tm_min = 0;
        t.tm_hour++;
        return mktime(&t);
    case WHEN_EVERY: {
        int e = j->every;
        if (e < 60) {               /* at the minutes that e divides, as cron counts */
            t.tm_min = (t.tm_min / e + 1) * e;
            return mktime(&t);      /* mktime carries 60 over into the next hour */
        }
        int h = e / 60;
        t.tm_min = 0;
        t.tm_hour = (t.tm_hour / h + 1) * h;
        return mktime(&t);
    }
    case WHEN_ONCE: {
        struct tm o = { 0 };
        o.tm_year = j->year - 1900;
        o.tm_mon = j->month - 1;
        o.tm_mday = j->day;
        o.tm_hour = j->hour;
        o.tm_min = j->minute;
        o.tm_isdst = -1;
        time_t at = mktime(&o);
        return at > now ? at : 0;
    }
    case WHEN_WEEKLY:
    default:
        t.tm_hour = j->hour;
        t.tm_min = j->minute;
        for (int add = 0; add < 8; add++) {
            struct tm c = t;
            c.tm_mday += add;
            time_t at = mktime(&c);
            struct tm back;
            localtime_r(&at, &back);
            if (at > now && (j->when != WHEN_WEEKLY || back.tm_wday == j->weekday % 7))
                return at;
        }
        return 0;
    }
}

/* the five cron fields */
static void cron_when(const Job *j, char *out, size_t n)
{
    switch (j->when) {
    case WHEN_WEEKLY: snprintf(out, n, "%d %d * * %d", j->minute, j->hour, j->weekday % 7); break;
    case WHEN_HOURLY: snprintf(out, n, "0 * * * *"); break;
    case WHEN_EVERY:
        if (j->every < 60)
            snprintf(out, n, "*/%d * * * *", j->every);
        else
            snprintf(out, n, "0 */%d * * *", j->every / 60);
        break;
    case WHEN_ONCE: snprintf(out, n, "%d %d %d %d *", j->minute, j->hour, j->day, j->month); break;
    default: snprintf(out, n, "%d %d * * *", j->minute, j->hour); break;
    }
}

/* ---- running a program, its output caught ---- */
static int run(char *const argv[], const char *input, Buf *out)
{
    int in[2] = { -1, -1 }, o[2];
    if (pipe2(o, O_CLOEXEC) != 0)
        return -1;
    if (input && pipe2(in, O_CLOEXEC) != 0) {
        close(o[0]);
        close(o[1]);
        return -1;
    }
    pid_t p = fork();
    if (p == 0) {
        dup2(input ? in[0] : open("/dev/null", O_RDONLY), 0);
        dup2(o[1], 1);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0)
            dup2(dn, 2);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(o[1]);
    if (input) {
        close(in[0]);
        size_t n = strlen(input), done = 0;
        while (done < n) {
            ssize_t w = write(in[1], input + done, n - done);
            if (w <= 0)
                break;
            done += (size_t) w;
        }
        close(in[1]);
    }
    char buf[8192];
    ssize_t got;
    while ((got = read(o[0], buf, sizeof buf - 1)) > 0) {
        buf[got] = 0;
        if (out)
            put(out, buf);
    }
    close(o[0]);
    int st = 0;
    if (p < 0)
        return -1;
    while (waitpid(p, &st, 0) < 0 && errno == EINTR)
        ;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* ---- cron ---- */
static void self_path(char *out, size_t n)
{
    ssize_t l = readlink("/proc/self/exe", out, n - 1);
    if (l <= 0)
        snprintf(out, n, "aicove");
    else
        out[l] = 0;
}

int jobs_cron_sync(char *msg, size_t n)
{
    const char *file = getenv("AICOVESX_CRONTAB");
    Buf old = { 0 };
    if (file && *file) {
        char *t = read_file(file);
        if (t) {
            put(&old, t);
            free(t);
        }
    } else {
        char *argv[] = { "crontab", "-l", NULL };
        run(argv, NULL, &old);      /* none yet: nothing (and a non-zero exit) */
    }
    Buf now = { 0 };
    put(&now, "");
    for (char *save = NULL, *line = strtok_r(old.s ? old.s : (char[]) { 0 }, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save))
        if (!strstr(line, MARK)) {  /* yours: as it is */
            put(&now, line);
            put(&now, "\n");
        }
    free(old.s);
    char exe[1024];
    self_path(exe, sizeof exe);
    Persona *ps;
    int np = personas_load(&ps), lines = 0;
    for (int i = 0; i < np; i++) {
        Job *js;
        int nj = jobs_load(&ps[i], &js);
        for (int k = 0; k < nj; k++) {
            if (js[k].paused)
                continue;
            char when[64];
            cron_when(&js[k], when, sizeof when);
            putf(&now, "%s '%s' --job '%s/%s' %s %s\n", when, exe, ps[i].id, js[k].id, MARK, js[k].name);
            lines++;
        }
        jobs_free(js, nj);
    }
    personas_free(ps, np);
    int err;
    if (file && *file) {
        err = text_write(file, now.s);
    } else {
        char *argv[] = { "crontab", "-", NULL };
        err = run(argv, now.s, NULL) == 0 ? 0 : EIO;
    }
    free(now.s);
    if (msg)
        snprintf(msg, n, err ? _("Couldn't write the crontab") : _("%d jobs in the crontab"), lines);
    return err;
}

/* ---- a run ---- */
static void used_now(void)
{
    llama_used();
}

/* the model that answers (its id into out), 0 none */
/* obj without key (a copy): the JSON has no way to take one out */
static SxJson *without_key(const SxJson *obj, const char *key)
{
    SxJson *o = sx_json_new_object();
    for (size_t i = 0; i < sx_json_len(obj); i++) {
        const char *k = sx_json_key_at(obj, i);
        if (!k || !strcmp(k, key))
            continue;
        char *t = sx_json_write(sx_json_at(obj, i), 0);
        sx_json_set(o, k, t ? sx_json_parse(t, (size_t) -1, NULL) : sx_json_new_null());
        free(t);
    }
    return o;
}

/* A job's tools in the context, as the chat's (main.c fit_then_send), waiting: past LC_TRIGGER its
 * older tool rounds are summed up (the newest stays word for word) and the summary goes after the
 * prompt under LC_HEADER; past LC_LAST with nothing left to sum up, no more tools (it answers). */
static void job_fit(SxJson **req, SxJson **msgs, char **tool_sum, int *no_tools, const char *system)
{
    for (int pass = 0; pass < 2 && !*no_tools; pass++) {
        char *mt = sx_json_write(*msgs, 0);
        sx_json_set(*req, "messages", mt ? sx_json_parse(mt, (size_t) -1, NULL) : sx_json_new_array());
        free(mt);
        char *all = sx_json_write(*req, 0);
        int n_ctx = 0, used = all ? lc_count_now(all, &n_ctx) : -1;
        free(all);
        if (used < 0 || n_ctx <= 0 || used <= LC_TRIGGER * n_ctx)
            return;
        int first = -1, newest = -1;
        for (int i = 0; i < (int) sx_json_len(*msgs); i++)
            if (sx_json_get(sx_json_at(*msgs, (size_t) i), "tool_calls")) {
                if (first < 0)
                    first = i;
                newest = i;
            }
        if (pass == 0 && first >= 0 && newest > first) {
            char why[400], *tr = lc_tools_transcript(*msgs, first, newest);
            char *sum = tr ? lc_sum_up_now(*tool_sum ? *tool_sum : "", tr, n_ctx, why, sizeof why) : NULL;
            free(tr);
            if (sum) {
                free(*tool_sum);
                *tool_sum = sum;
                SxJson *now = sx_json_new_array(), *sm = sx_json_new_object();
                char *text = NULL;
                if (asprintf(&text, "%s%s%s\n%s", system && *system ? system : "", system && *system ? "\n\n" : "",
                             LC_HEADER, sum) < 0)
                    text = NULL;
                sx_json_set(sm, "role", sx_json_new_string("system"));
                sx_json_set(sm, "content", sx_json_new_string(text ? text : sum));
                free(text);
                sx_json_push(now, sm);
                for (int i = 0; i < (int) sx_json_len(*msgs); i++) {
                    const SxJson *one = sx_json_at(*msgs, (size_t) i);
                    if ((i >= first && i < newest) || !strcmp(sx_json_str_or(sx_json_get(one, "role"), ""), "system"))
                        continue;   /* the summed-up rounds, and the old system message (in sm now) */
                    char *t = sx_json_write(one, 0);
                    sx_json_push(now, t ? sx_json_parse(t, (size_t) -1, NULL) : sx_json_new_object());
                    free(t);
                }
                sx_json_free(*msgs);
                *msgs = now;
                continue;           /* counted again */
            }
        }
        if (used > LC_LAST * n_ctx) {
            SxJson *r = without_key(*req, "tools");
            sx_json_free(*req);
            *req = r;
            *no_tools = 1;
        }
        return;
    }
}

static int answering(char *out, size_t n)
{
    Buf b = { 0 };
    char *argv[] = { "curl", "-s", "--max-time", "3", (char *) ai_url("/v1/models"), NULL };
    int ok = run(argv, NULL, &b) == 0 && b.s;
    *out = 0;
    if (ok) {
        SxJson *j = sx_json_parse(b.s, (size_t) -1, NULL);
        const char *id = sx_json_str(sx_json_get(sx_json_at(sx_json_get(j, "data"), 0), "id"));
        if (id)
            snprintf(out, n, "%s", id);
        sx_json_free(j);
    }
    free(b.s);
    return *out != 0;
}

/* none answers: the persona's model started (its first in models: that slynxsys has here), waited for */
static int start_model(const Persona *p, const char *wanted, char *running, size_t n, char *err, size_t en)
{
    if (!llama_running(NULL, 0)) {
        static Launcher l[64];
        int nl = llama_launchers_load(l, 64), pick = -1;
        char list[700];                 /* the job's own model first, then the persona's */
        snprintf(list, sizeof list, "%s%s%s", wanted ? wanted : "", wanted && *wanted ? "," : "", p->models);
        for (char *save = NULL, *one = strtok_r(list, ",", &save); one && pick < 0; one = strtok_r(NULL, ",", &save)) {
            sx_trim(one);
            for (int i = 0; i < nl; i++)
                if (!strcasecmp(l[i].id, one) && !*l[i].host && l[i].present)
                    pick = i;
        }
        for (int i = 0; i < nl && pick < 0; i++)    /* else the first that can run here */
            if (!*l[i].host && l[i].present)
                pick = i;
        if (pick < 0) {
            snprintf(err, en, "%s", _("No model to start"));
            return 0;
        }
        if (!llama_start(&l[pick], err, (int) en))
            return 0;
    }
    for (int i = 0; i < 600; i++) {     /* a big model takes its time: 10 minutes at most */
        if (answering(running, n))
            return 1;
        if (!llama_running(NULL, 0)) {
            snprintf(err, en, "%s", _("The model stopped while starting"));
            return 0;
        }
        sleep(1);
    }
    snprintf(err, en, "%s", _("The model didn't answer in time"));
    return 0;
}

/* the chat it makes: your task, its answer, as in the chats window */
static void put_message(Buf *b, const char *who, const char *text)
{
    putf(b, ">> %s\n", who);
    for (const char *line = text; *line;) {
        const char *eol = strchr(line, '\n');
        size_t len = eol ? (size_t) (eol - line) : strlen(line);
        if (len >= 2 && line[0] == '>' && line[1] == '>')
            put(b, " ");
        char part[2048];
        while (len) {
            size_t k = len < sizeof part - 1 ? len : sizeof part - 1;
            memcpy(part, line, k);
            part[k] = 0;
            put(b, part);
            line += k;
            len -= k;
        }
        put(b, "\n");
        line = eol ? eol + 1 : line;
        if (!eol)
            break;
    }
}

int job_run(const char *persona_id, const char *job_id)
{
    Persona p;
    if (!persona_load(persona_id, &p)) {
        fprintf(stderr, "aicove: no persona %s\n", persona_id);
        return 2;
    }
    Job j;
    if (!job_load(&p, job_id, &j)) {
        fprintf(stderr, "aicove: %s has no job %s\n", p.name, job_id);
        persona_free(&p);
        return 2;
    }
    char running[300], err[700] = "";
    int ok = answering(running, sizeof running) || start_model(&p, j.model, running, sizeof running, err, sizeof err);
    char *answer = NULL;
    char pics[8][200];              /* pictures it made */
    int n_pics = 0;
    if (ok) {
        used_now();
        SxJson *req = sx_json_new_object(), *msgs = sx_json_new_array();
        /* its knowledge after the prompt (as in the chat): the model's context from /props */
        int n_ctx = 8192, look_up = 0;
        {
            Buf pr = { 0 };
            char *argv[] = { "curl", "-s", "--max-time", "20", (char *) ai_url("/props"), NULL };
            if (run(argv, NULL, &pr) == 0 && pr.s) {
                SxJson *j = sx_json_parse(pr.s, (size_t) -1, NULL);
                long n = sx_json_int(sx_json_get(sx_json_get(j, "default_generation_settings"), "n_ctx"), 0);
                if (n > 0)
                    n_ctx = (int) n;
                sx_json_free(j);
            }
            free(pr.s);
        }
        char *known = knowledge_for_prompt(&p, n_ctx, 1, &look_up), *system = NULL;
        if (asprintf(&system, "%s%s%s%s%s", p.prompt, *p.prompt && known && *known ? "\n\n" : "", known ? known : "",
                     *p.files ? "\n\n" : "", *p.files ? FILES_HINT : "") < 0)
            system = NULL;
        free(known);
        if (system && *sx_trim(system)) {
            SxJson *m = sx_json_new_object();
            sx_json_set(m, "role", sx_json_new_string("system"));
            sx_json_set(m, "content", sx_json_new_string(system));
            sx_json_push(msgs, m);
        }
        char *tool_sum = NULL;      /* its older tool rounds summed up (job_fit) */
        int no_tools = 0;
        SxJson *m = sx_json_new_object();
        sx_json_set(m, "role", sx_json_new_string("user"));
        sx_json_set(m, "content", sx_json_new_string(j.task));
        sx_json_push(msgs, m);
        sx_json_set(req, "stream", sx_json_new_bool(0));
        SxJson *defs = aitools_defs(j.tools);
        SxJson *ft = files_tools(p.files);      /* this machine's files, as its "files:" says */
        SxJson *mt = machines_tools(p.machines, 0);     /* its machines: looking only (nobody to say yes) */
        if (mt) {
            if (!defs)
                defs = sx_json_new_array();
            for (int i = 0; i < (int) sx_json_len(mt); i++) {
                char *t = sx_json_write(sx_json_at(mt, i), 0);
                sx_json_push(defs, t ? sx_json_parse(t, (size_t) -1, NULL) : sx_json_new_object());
                free(t);
            }
            sx_json_free(mt);
        }
        if (ft) {
            if (!defs)
                defs = sx_json_new_array();
            for (int i = 0; i < (int) sx_json_len(ft); i++) {
                char *t = sx_json_write(sx_json_at(ft, i), 0);
                sx_json_push(defs, t ? sx_json_parse(t, (size_t) -1, NULL) : sx_json_new_object());
                free(t);
            }
            sx_json_free(ft);
        }
        if (look_up) {              /* too big for the prompt: looked up */
            SxJson *k = knowledge_tools();
            if (!defs)
                defs = sx_json_new_array();
            for (int i = 0; i < (int) sx_json_len(k); i++) {
                char *t = sx_json_write(sx_json_at(k, i), 0);
                sx_json_push(defs, t ? sx_json_parse(t, (size_t) -1, NULL) : sx_json_new_object());
                free(t);
            }
            sx_json_free(k);
        }
        if (defs)
            sx_json_set(req, "tools", defs);
        persona_settings_to(&p, running, req);
        never_to(req, running);
        while (!answer && !*err) {        /* no fixed number of rounds: the context ends it (job_fit) */
            char *mt = sx_json_write(msgs, 0);     /* the messages so far (with the tools' answers) */
            sx_json_set(req, "messages", mt ? sx_json_parse(mt, (size_t) -1, NULL) : sx_json_new_array());
            free(mt);
            char *raw = sx_json_write(req, 0), *body = raw ? ai_request(raw) : NULL;
            free(raw);
            Buf out = { 0 };
            char *argv[] = { "curl", "-s", "--max-time", "1800", "-H", "Content-Type: application/json",
                             "--data-binary", "@-", (char *) ai_url("/v1/chat/completions"), NULL };
            int code = body ? run(argv, body, &out) : -1;
            free(body);
            SxJson *res = code == 0 && out.s ? sx_json_parse(out.s, (size_t) -1, NULL) : NULL;
            SxJson *msg = sx_json_get(sx_json_at(sx_json_get(res, "choices"), 0), "message");
            const char *text = sx_json_str(sx_json_get(msg, "content"));
            const char *e = sx_json_str(sx_json_get(sx_json_get(res, "error"), "message"));
            SxJson *calls = sx_json_get(msg, "tool_calls");
            if (calls && sx_json_len(calls) && !no_tools) {     /* tools first, then it goes on */
                SxJson *a_ = sx_json_new_object();
                sx_json_set(a_, "role", sx_json_new_string("assistant"));
                sx_json_set(a_, "content", sx_json_new_string(text ? text : ""));
                char *ct = sx_json_write(calls, 0);
                sx_json_set(a_, "tool_calls", ct ? sx_json_parse(ct, (size_t) -1, NULL) : sx_json_new_array());
                free(ct);
                sx_json_push(msgs, a_);
                for (int k = 0; k < (int) sx_json_len(calls); k++) {
                    SxJson *c = sx_json_at(calls, k), *fn = sx_json_get(c, "function");
                    const char *name = sx_json_str(sx_json_get(fn, "name")), *args = sx_json_str(sx_json_get(fn, "arguments"));
                    char pic[200] = "";
                    char *result;
                    if (files_is_write(name)) {     /* nobody here to ask: as AIcove, not approved */
                        char *answer, *title = NULL, *message = NULL;
                        FilesWrite *fw = files_prepare(&p, name, args ? args : "{}", &answer, &title, &message);
                        result = fw ? files_commit(fw, 0) : answer;
                        free(title);
                        free(message);
                    } else if (files_is_tool(name))
                        result = files_run(&p, name, args ? args : "{}");
                    else if (machines_is_run(name))     /* nobody here to say yes */
                        result = machines_refuse(&p, args ? args : "{}");
                    else if (machines_is_tool(name))
                        result = machines_look_now(&p, name, args ? args : "{}");
                    else if (knowledge_is_tool(name))
                        result = knowledge_run(&p, name, args ? args : "{}");
                    else
                        result = aitools_run_now(p.dir, p.lora, name ? name : "", args ? args : "{}", pic, sizeof pic);
                    if (*pic && n_pics < 8)     /* goes into its chat, after the answer */
                        snprintf(pics[n_pics++], sizeof pics[0], "%s", pic);
                    SxJson *t = sx_json_new_object();
                    sx_json_set(t, "role", sx_json_new_string("tool"));
                    sx_json_set(t, "tool_call_id", sx_json_new_string(sx_json_str(sx_json_get(c, "id")) ?: "call"));
                    sx_json_set(t, "content", sx_json_new_string(result ? result : ""));
                    sx_json_push(msgs, t);
                    free(result);
                }
                /* a helper (pictures) put the model away (one GPU): back before it goes on */
                if (!answering(running, sizeof running))
                    start_model(&p, j.model, running, sizeof running, err, sizeof err);
                if (!*err)
                    job_fit(&req, &msgs, &tool_sum, &no_tools, system);
            } else if (text && *text) {
                answer = strdup(text);
            } else {
                snprintf(err, sizeof err, "%s", e ? e : code == 0 ? _("No answer") : _("The model didn't answer"));
            }
            sx_json_free(res);
            free(out.s);
        }
        sx_json_free(req);
        sx_json_free(msgs);
        free(tool_sum);
        free(system);
        used_now();
    }
    j.last_run = time(NULL);
    *j.last_error = 0;
    char gist[400] = "";            /* the notice: how the answer begins */
    if (answer) {
        size_t k = 0;
        for (const char *a = answer; *a && k < 300; a++)
            gist[k++] = *a == '\n' ? ' ' : *a;
        while (k && ((unsigned char) gist[k - 1] & 0xc0) == 0x80)   /* never half a letter */
            k--;
        if (k && (unsigned char) gist[k - 1] >= 0xc0)
            k--;
        gist[k] = 0;
        if (strlen(answer) > k)
            snprintf(gist + k, sizeof gist - k, " …");
    }
    if (answer) {                   /* a chat of its own, as the chats window shows them */
        struct tm tm;
        localtime_r(&j.last_run, &tm);
        char file[64];
        strftime(file, sizeof file, "%Y-%m-%d-%H%M%S.txt", &tm);
        Buf c = { 0 };
        char num[32], model[300];       /* "Shout 12", and the model that really answered */
        snprintf(num, sizeof num, " %d", history_next_run(&p, j.name));
        history_model_name(running, model, sizeof model);
        put(&c, "title: ");
        put(&c, j.name);
        put(&c, num);
        put(&c, "\nmodel: ");
        put(&c, model);
        put(&c, "\n\n");
        put_message(&c, "you", j.task);
        put(&c, "\n");
        put_message(&c, p.name, answer);
        for (int k = 0; k < n_pics; k++) {
            put(&c, "\n");
            put_message(&c, "picture", pics[k]);
        }
        char path[1300];
        snprintf(path, sizeof path, "%s/chats/%s", p.dir, file);
        if (c.s && text_write(path, c.s) == 0)
            snprintf(j.last_result, sizeof j.last_result, "%s", file);
        else
            snprintf(j.last_error, sizeof j.last_error, "%s", _("Couldn't save the answer"));
        free(c.s);
        free(answer);
    } else {
        snprintf(j.last_error, sizeof j.last_error, "%.299s", err);
    }
    save_state(&p, &j);
    char title[300];
    snprintf(title, sizeof title, "%s: %s", p.name, j.name);
    if (*j.last_result) {               /* a click on it: the chat it wrote, in AIcove */
        char what[300];
        snprintf(what, sizeof what, "%s/%s", p.id, j.last_result);
        notice_send_open(title, *j.last_error ? j.last_error : gist, what);
    } else {
        notice_send(title, *j.last_error ? j.last_error : gist);
    }
    if (j.when == WHEN_ONCE) {      /* done: it doesn't come again */
        j.paused = 1;
        job_save(&p, &j);
        jobs_cron_sync(NULL, 0);
    }
    int rc = *j.last_error ? 1 : 0;
    if (rc)
        fprintf(stderr, "aicove: %s/%s: %s\n", persona_id, job_id, j.last_error);
    job_free(&j);
    persona_free(&p);
    return rc;
}
