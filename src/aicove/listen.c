/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Talking instead of typing: hold the microphone, talk, let go; the words come back as text for the
 * message field. The speech server is a tool (Settings → Listen: whisper.cpp's whisper-server,
 * tool "whisper"), started when needed, here or on another machine (through the tunnel, as the
 * voice and the pictures). While held, pw-record (else arecord) records 16 kHz mono WAV, what
 * whisper-server takes as it is; on letting go it's sent to its /inference (multipart, JSON back:
 * {"text": …}). The recording is a file in the cache, overwritten each time; nothing else is kept. */
#define _GNU_SOURCE
#include "listen.h"
#include "../settings/tools.h"
#include "../settings/remote.h"
#include "json.h"
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *const KIND[] = { "whisper", "listen", "stt", NULL };

/* another machine's when the setting says so, else a running one here, else the first here, else
 * another machine's that has one */
static int find_listen(Tool *out)
{
    const char *from = sx_setting_get("ai", "listen-from");
    if (from && *from && strcmp(from, "here"))
        return remote_helper_tool_on(KIND, from, out);
    static Tool t[TOOL_MAX];
    int nt = tools_load(t, TOOL_MAX), first = -1, running = -1;
    for (int i = 0; i < nt; i++) {
        if (!*t[i].address)
            continue;
        int is = 0;
        for (int k = 0; KIND[k] && !is; k++)
            is = !strncmp(t[i].id, KIND[k], strlen(KIND[k]));
        if (!is)
            continue;
        if (first < 0)
            first = i;
        if (running < 0 && tool_state(&t[i]) == TOOL_RUNNING)
            running = i;
    }
    int k = running >= 0 ? running : first;
    if (k < 0)
        return remote_helper_tool(KIND, out);
    *out = t[k];
    return 1;
}

static int answers(const char *base)
{
    char url[400];
    snprintf(url, sizeof url, "%s/", base);
    char *argv[] = { "curl", "-s", "-o", "/dev/null", "--max-time", "1", url, NULL };
    return sx_run(argv, NULL, NULL, SX_RUN_QUIET, NULL) == 0;
}

static int have(const char *prog)
{
    char *argv[] = { "sh", "-c", "command -v \"$0\" >/dev/null", (char *) prog, NULL };
    return sx_run(argv, NULL, NULL, SX_RUN_QUIET, NULL) == 0;
}

static struct {
    SxApp *app;
    ListenDone done;
    void *data;
    Tool tool;
    char base[300];                 /* the server's address, no / at the end */
    char wav[1100];
    pid_t rec;                      /* the recorder while held, 0 none */
    int ending;                     /* let go: waiting for the recorder, the server, the text */
    int waits;                      /* half seconds waited for the server */
} L;

static void finish(const char *text, const char *error)
{
    L.ending = 0;
    ListenDone done = L.done;
    L.done = NULL;
    if (done)
        done(text, error, L.data);
}

static void transcribed(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    (void) data;
    unlink(L.wav);
    if (code != 0 || !out) {
        finish(NULL, _("The speech server didn't answer."));
        return;
    }
    SxJson *j = sx_json_parse(out, (size_t) -1, NULL);
    const char *text = sx_json_str(sx_json_get(j, "text"));
    const char *err = sx_json_str(sx_json_get(j, "error"));
    if (!text) {
        char m[400];
        snprintf(m, sizeof m, _("The speech server says: %.300s"), err ? err : out);
        sx_json_free(j);
        finish(NULL, m);
        return;
    }
    char *t = strdup(text);
    sx_json_free(j);
    if (!t) {
        finish(NULL, _("Out of memory."));
        return;
    }
    sx_trim(t);
    finish(*t ? t : NULL, *t ? NULL : _("Nothing heard."));
    free(t);
}

static void send_it(void)
{
    char url[400], file[1200];
    snprintf(url, sizeof url, "%s/inference", L.base);
    snprintf(file, sizeof file, "file=@%s", L.wav);
    char *argv[] = { "curl", "-s", "--max-time", "120", "-F", file, "-F", "temperature=0.0",
                     "-F", "response_format=json", url, NULL };
    remote_tool_used(&L.tool);
    if (sx_run_async(L.app, argv, NULL, NULL, SX_RUN_QUIET, transcribed, NULL) <= 0)
        finish(NULL, _("curl couldn't be started."));
}

/* the server was started on the first press: until it answers (a minute at most) */
static void wait_server(SxApp *app, void *data)
{
    (void) app;
    (void) data;
    if (answers(L.base)) {
        send_it();
        return;
    }
    if (++L.waits > 120) {
        unlink(L.wav);
        finish(NULL, _("The speech server didn't start (Settings → Listen)."));
        return;
    }
    sx_after(L.app, 500, wait_server, NULL);
}

static void recorded(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    (void) code;
    (void) out;
    (void) data;
    L.rec = 0;
    if (!L.ending)                  /* it ended by itself while held (no microphone …) */
        L.ending = 1;
    struct stat st;
    if (stat(L.wav, &st) != 0 || st.st_size < 44 + 16000) {   /* under half a second: nothing said */
        unlink(L.wav);
        finish(NULL, _("Too short: hold it while you talk."));
        return;
    }
    L.waits = 0;
    wait_server(NULL, NULL);
}

int listen_begin(SxApp *app, ListenDone done, void *data, char *msg, int len)
{
    if (L.rec || L.ending) {
        snprintf(msg, (size_t) len, "%s", _("Still busy with the last one."));
        return 0;
    }
    if (!find_listen(&L.tool)) {
        snprintf(msg, (size_t) len, "%s", _("No speech server (Settings → Listen)."));
        return 0;
    }
    L.app = app;
    L.done = done;
    L.data = data;
    snprintf(L.base, sizeof L.base, "%s%s", strstr(L.tool.address, "://") ? "" : "http://", L.tool.address);
    size_t bl = strlen(L.base);
    while (bl && L.base[bl - 1] == '/')
        L.base[--bl] = 0;
    char dir[1024];
    const char *c = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    if (c && *c == '/')
        snprintf(dir, sizeof dir, "%s/aicove", c);
    else
        snprintf(dir, sizeof dir, "%s/.cache/aicove", home ? home : "");
    sx_mkdirs(dir, 0700);
    snprintf(L.wav, sizeof L.wav, "%s/listen.wav", dir);
    unlink(L.wav);
    char *pw[] = { "pw-record", "--rate", "16000", "--channels", "1", "--format", "s16", L.wav, NULL };
    char *ar[] = { "arecord", "-q", "-f", "S16_LE", "-r", "16000", "-c", "1", "-t", "wav", L.wav, NULL };
    char **argv = have("pw-record") ? pw : have("arecord") ? ar : NULL;
    if (!argv) {
        snprintf(msg, (size_t) len, "%s", _("Nothing to record with: pw-record or arecord."));
        return 0;
    }
    L.ending = 0;
    L.rec = sx_run_async(app, argv, NULL, NULL, SX_RUN_QUIET, recorded, NULL);
    if (L.rec <= 0) {
        L.rec = 0;
        snprintf(msg, (size_t) len, "%s", _("The recording didn't start."));
        return 0;
    }
    /* the server meanwhile, so it's there when you let go */
    remote_tool_used(&L.tool);
    if (!answers(L.base)) {
        static Tool all[TOOL_MAX];
        int na = tools_load(all, TOOL_MAX);
        char m[300];
        tool_start(all, na, &L.tool, m, sizeof m);
    }
    return 1;
}

/* sx_run_async's pid is the small process that waits for the program: the recorder is its child.
 * The signal goes to the recorder itself, so it closes its file properly (SIGINT, as Ctrl+C would) */
static pid_t recorder(pid_t m)
{
    char path[64], buf[64] = "";
    snprintf(path, sizeof path, "/proc/%d/task/%d/children", (int) m, (int) m);
    FILE *f = fopen(path, "re");
    if (f) {
        if (!fgets(buf, sizeof buf, f))
            *buf = 0;
        fclose(f);
    }
    return (pid_t) atoi(buf);
}

static void nudge(SxApp *app, void *data)
{
    (void) app;
    long round = (long) (intptr_t) data;
    if (!L.rec)                     /* it ended: recorded() has it */
        return;
    pid_t r = recorder(L.rec);
    if (round == 0) {               /* SIGINT ignored (started from a script): SIGTERM closes it too */
        if (r > 0)
            kill(r, SIGTERM);
        sx_after(L.app, 1500, nudge, (void *) (intptr_t) 1);
    } else {
        kill(-L.rec, SIGKILL);      /* it hangs: it and its waiter go */
    }
}

void listen_end(void)
{
    if (!L.rec)
        return;
    L.ending = 1;
    pid_t r = recorder(L.rec);
    kill(r > 0 ? r : L.rec, SIGINT);   /* the recorder closes its file and ends: recorded() goes on */
    sx_after(L.app, 1500, nudge, (void *) (intptr_t) 0);
}

int listen_busy(void) { return L.rec || L.ending; }
