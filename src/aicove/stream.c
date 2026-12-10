/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* An answer as it comes. curl -N posts the chat to llama-server's /v1/chat/completions and passes
 * every line on the moment it arrives; the main loop watches its pipe (sx_watch), so the window
 * stays alive while the words drop in. Stop = curl's process group gets SIGTERM.
 *
 * The chat goes to curl on its stdin (--data-binary @-), never on its command line: what you write
 * isn't in ps for every user of the machine to read, and a long chat can't hit the command line's
 * limit. A small writer process feeds it, so a big chat can't jam our window (as lib/run.c does).
 *
 * What comes back is server-sent events: "data: {json}" lines, "data: [DONE]" at the end. A line
 * that isn't one is kept: when nothing came, it's the server's error ({"error":{"message":…}}). */
#define _GNU_SOURCE
#include "stream.h"
#include "../settings/llama.h"
#include "../settings/remote.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define LINE_MAX_BYTES (4 * 1024 * 1024)   /* one event's line; longer: something is wrong */

struct Stream {
    SxApp *app;
    pid_t pid, writer;
    int fd;
    StreamCalls calls;
    char *line;                     /* the line being read, not ended yet */
    size_t len, cap;
    char other[1024];               /* the first line that wasn't an event (an error, likely) */
    int got_text, stopped, overflow;
    int got_think;                  /* it thought (words in the fold) */
    int out_of_length;              /* the server ended it at max_tokens (finish_reason "length") */
    int in_think;                   /* the text began with <think>: thinking until </think> (-1 not known yet) */
    int busy_timer;                 /* tells the idle stop the model is busy, every 30 s until the end */
    /* tools the model asks for, put together from its pieces */
    struct {
        char id[96], name[96];
        char *args;
        size_t args_len;
    } call[8];
    int n_calls;
};

static void event(Stream *s, const char *json)
{
    SxJson *j = sx_json_parse(json, (size_t) -1, NULL);
    SxJson *delta = sx_json_get(sx_json_at(sx_json_get(j, "choices"), 0), "delta");
    const char *text = sx_json_str(sx_json_get(delta, "content"));
    const char *think = sx_json_str(sx_json_get(delta, "reasoning_content"));
    const char *why = sx_json_str(sx_json_get(sx_json_at(sx_json_get(j, "choices"), 0), "finish_reason"));
    if (why && !strcmp(why, "length"))
        s->out_of_length = 1;
    if (think && *think) {
        s->got_think = 1;
        if (s->calls.thinking)
            s->calls.thinking(think, s->calls.data);
    }
    char *buf = text && *text ? strdup(text) : NULL, *t = buf;
    if (t) {                        /* Some templates put the thinking into the text inside <think> ... </think>. */
        if (s->in_think < 0) {
            char *p = t;
            while (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r')
                p++;
            s->in_think = !strncmp(p, "<think>", 7);
            if (s->in_think)
                t = p + 7;
        }
        if (s->in_think == 1) {
            char *close = strstr(t, "</think>");
            if (close)
                *close = 0;
            if (*t)
                s->got_think = 1;
            if (*t && s->calls.thinking)
                s->calls.thinking(t, s->calls.data);
            if (close) {
                s->in_think = 0;
                t = close + 8;
                while (*t == '\n')
                    t++;
            } else
                t = NULL;
        }
        if (t && *t) {
            s->got_text = 1;
            s->calls.piece(t, s->calls.data);
        }
        free(buf);
    }
    SxJson *tc = sx_json_get(delta, "tool_calls");     /* a tool asked for, in pieces */
    for (int k = 0; k < (int) sx_json_len(tc); k++) {
        SxJson *el = sx_json_at(tc, k), *fn = sx_json_get(el, "function");
        int i = (int) sx_json_int(sx_json_get(el, "index"), k);
        if (i < 0 || i >= 8)
            continue;
        if (i >= s->n_calls)
            s->n_calls = i + 1;
        const char *id = sx_json_str(sx_json_get(el, "id")), *name = sx_json_str(sx_json_get(fn, "name")),
                   *args = sx_json_str(sx_json_get(fn, "arguments"));
        if (id && *id)
            snprintf(s->call[i].id, sizeof s->call[i].id, "%s", id);
        if (name && *name)
            snprintf(s->call[i].name, sizeof s->call[i].name, "%s", name);
        if (args && *args) {
            size_t n = strlen(args);
            char *t = realloc(s->call[i].args, s->call[i].args_len + n + 1);
            if (t) {
                memcpy(t + s->call[i].args_len, args, n + 1);
                s->call[i].args = t;
                s->call[i].args_len += n;
            }
        }
        s->got_text = 1;            /* a tool asked for is an answer too */
        if (s->calls.thinking)
            s->calls.thinking(NULL, s->calls.data);
    }
    SxJson *timings = sx_json_get(j, "timings");    /* the last one: how many, how fast */
    if (timings && s->calls.stats) {
        int n = (int) sx_json_int(sx_json_get(timings, "predicted_n"), 0);
        double ps = sx_json_double(sx_json_get(timings, "predicted_per_second"), 0);
        int used = (int) (sx_json_int(sx_json_get(timings, "cache_n"), 0) +
                          sx_json_int(sx_json_get(timings, "prompt_n"), 0)) + (n > 0 ? n : 0);
        if (n > 0)
            s->calls.stats(n, ps, used, s->calls.data);
    }
    const char *err = sx_json_str(sx_json_get(sx_json_get(j, "error"), "message"));
    if (err && !*s->other)
        snprintf(s->other, sizeof s->other, "%s", err);
    sx_json_free(j);
}

static void line_done(Stream *s)
{
    char *l = s->line;
    l[s->len] = 0;
    if (s->len && l[s->len - 1] == '\r')
        l[--s->len] = 0;
    if (!strncmp(l, "data:", 5)) {
        const char *json = l + 5;
        while (*json == ' ')
            json++;
        if (strcmp(json, "[DONE]"))
            event(s, json);
    } else if (*l && !*s->other) {
        snprintf(s->other, sizeof s->other, "%s", l);
    }
    s->len = 0;
}

/* the request with the model's name in it when the server behind the tunnel wants one (Ollama, LM
 * Studio on another machine: they serve several); else as it is. malloc'd */
char *ai_request(const char *request)
{
    char name[128];
    remote_served_model(name, sizeof name);
    if (!*name || !request || *request != '{' || strstr(request, "\"model\":"))
        return strdup(request ? request : "");
    SxJson *v = sx_json_new_string(name);
    char *quoted = sx_json_write(v, 0);
    sx_json_free(v);
    size_t len = strlen(request) + strlen(quoted ? quoted : "\"\"") + 16;
    char *out = malloc(len);
    if (out)
        snprintf(out, len, "{\"model\":%s%s%s", quoted ? quoted : "\"\"", request[1] == '}' ? "" : ",", request + 1);
    free(quoted);
    return out ? out : strdup(request);
}

const char *ai_url(const char *path)
{
    static char url[600];
    const char *server = getenv("AICOVESX_SERVER");
    snprintf(url, sizeof url, "%s%s", server && *server ? server : AI_SERVER, path);
    return url;
}

/* the server's error in words a person can use */
static void error_text(Stream *s, int code, char *out, size_t n)
{
    if (code == 7)
        snprintf(out, n, "%s", _("No model runs."));
    else if (code == 127)
        snprintf(out, n, "%s", _("curl isn't installed: AIcove talks to the model through it."));
    else if (code == 28)
        snprintf(out, n, "%s", _("The model took too long to answer."));
    else if (code == 52 || code == 56)
        snprintf(out, n, "%s", _("The model stopped in the middle (it may have run out of memory)."));
    else if (*s->other) {
        SxJson *j = sx_json_parse(s->other, (size_t) -1, NULL);
        const char *m = sx_json_str(sx_json_get(sx_json_get(j, "error"), "message"));
        snprintf(out, n, _("The model's server says: %.300s"), m ? m : s->other);
        sx_json_free(j);
    } else if (code)
        snprintf(out, n, _("Talking to the model failed (curl %d)."), code);
    else if (s->got_think && s->out_of_length)
        snprintf(out, n, "%s", _("Out of length while thinking: Length longer, or Thinking off."));
    else if (s->got_think)
        snprintf(out, n, "%s", _("Only thinking, no answer."));
    else
        snprintf(out, n, "%s", _("The model gave no answer."));
}

static void finish(Stream *s)
{
    sx_after_cancel(s->app, s->busy_timer);
    sx_unwatch(s->app, s->fd);
    close(s->fd);
    if (s->len)
        line_done(s);
    int st = 0, code = -1;
    while (waitpid(s->pid, &st, 0) < 0 && errno == EINTR)
        ;
    if (WIFEXITED(st))
        code = WEXITSTATUS(st);
    while (s->writer > 0 && waitpid(s->writer, NULL, 0) < 0 && errno == EINTR)
        ;
    char err[512];
    const char *e = NULL;
    if (!s->stopped && (code != 0 || !s->got_text)) {
        if (s->overflow)
            snprintf(err, sizeof err, "%s", _("The model's server sent something far too long."));
        else
            error_text(s, code, err, sizeof err);
        e = err;
    }
    StreamCalls c = s->calls;
    char *calls = NULL;
    if (s->n_calls && !s->stopped && !e) {     /* the tools it asked for, as one JSON array */
        SxJson *arr = sx_json_new_array();
        for (int i = 0; i < s->n_calls; i++) {
            if (!*s->call[i].name)
                continue;
            SxJson *o = sx_json_new_object(), *fn = sx_json_new_object();
            char id[120];
            snprintf(id, sizeof id, "%s", *s->call[i].id ? s->call[i].id : "call");
            if (!*s->call[i].id)
                snprintf(id, sizeof id, "call_%d", i);
            sx_json_set(o, "id", sx_json_new_string(id));
            sx_json_set(o, "type", sx_json_new_string("function"));
            sx_json_set(fn, "name", sx_json_new_string(s->call[i].name));
            sx_json_set(fn, "arguments", sx_json_new_string(s->call[i].args ? s->call[i].args : "{}"));
            sx_json_set(o, "function", fn);
            sx_json_push(arr, o);
        }
        calls = sx_json_len(arr) ? sx_json_write(arr, 0) : NULL;
        sx_json_free(arr);
    }
    for (int i = 0; i < 8; i++)
        free(s->call[i].args);
    free(s->line);
    free(s);
    if (calls && c.tool_calls)
        c.tool_calls(calls, c.data);
    free(calls);
    c.done(e, c.data);
}

/* a model with an answer open is busy, not idle: reading the prompt (nothing comes back yet),
 * thinking, writing. The idle stop (10 minutes by default) counted from Send only and stopped a
 * long read or think halfway, with no answer at all */
static void busy(SxApp *app, void *data)
{
    Stream *s = data;
    llama_used();
    s->busy_timer = sx_after(app, 30000, busy, s);
}

static void ready(SxApp *app, void *data)
{
    (void) app;
    Stream *s = data;
    char buf[16384];
    ssize_t got = read(s->fd, buf, sizeof buf);
    if (got < 0 && (errno == EINTR || errno == EAGAIN))
        return;
    if (got <= 0) {
        finish(s);
        return;
    }
    for (ssize_t i = 0; i < got; i++) {
        if (buf[i] == '\n') {
            if (!s->overflow)
                line_done(s);
            s->len = 0;
            continue;
        }
        if (s->overflow)
            continue;
        if (s->len + 2 > s->cap) {
            size_t cap = s->cap ? s->cap * 2 : 4096;
            char *t = cap <= LINE_MAX_BYTES ? realloc(s->line, cap) : NULL;
            if (!t) {               /* too long or no memory: this answer is over */
                s->overflow = 1;
                kill(-s->pid, SIGTERM);
                continue;
            }
            s->line = t;
            s->cap = cap;
        }
        s->line[s->len++] = buf[i];
    }
}

Stream *stream_start(SxApp *app, const char *request, const StreamCalls *calls)
{
    int in[2], out[2];
    if (pipe2(in, O_CLOEXEC))
        return NULL;
    if (pipe2(out, O_CLOEXEC)) {
        close(in[0]);
        close(in[1]);
        return NULL;
    }
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);              /* its own group: Stop ends curl and nothing else */
        dup2(in[0], 0);
        dup2(out[1], 1);
        int null = open("/dev/null", O_WRONLY);
        if (null >= 0)
            dup2(null, 2);
        sx_close_from(3);
        char *argv[] = { "curl", "-sS", "-N", "-X", "POST", "-H", "Content-Type: application/json",
                         "--data-binary", "@-", "--connect-timeout", "5", (char *) ai_url("/v1/chat/completions"), NULL };
        execvp(argv[0], argv);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    if (pid < 0) {
        close(in[1]);
        close(out[0]);
        return NULL;
    }
    setpgid(pid, pid);
    /* the writer: the chat into curl's stdin, then gone */
    pid_t writer = fork();
    if (writer == 0) {
        signal(SIGPIPE, SIG_DFL);
        char *req = ai_request(request);    /* with the model's name, when its server wants one */
        const char *p = req ? req : request;
        size_t left = strlen(p);
        while (left) {
            ssize_t w = write(in[1], p, left);
            if (w < 0 && errno == EINTR)
                continue;
            if (w <= 0)
                break;
            p += w;
            left -= (size_t) w;
        }
        _exit(0);
    }
    close(in[1]);
    Stream *s = calloc(1, sizeof *s);
    if (!s || !sx_watch(app, out[0], ready, s)) {
        kill(-pid, SIGTERM);
        close(out[0]);
        waitpid(pid, NULL, 0);
        if (writer > 0)
            waitpid(writer, NULL, 0);
        free(s);
        return NULL;
    }
    s->app = app;
    s->in_think = -1;
    s->pid = pid;
    s->writer = writer;
    s->fd = out[0];
    s->calls = *calls;
    s->busy_timer = sx_after(app, 30000, busy, s);     /* Send itself was "used" already */
    return s;
}

void stream_stop(Stream *s)
{
    if (s && !s->stopped) {
        s->stopped = 1;
        kill(-s->pid, SIGTERM);
    }
}
