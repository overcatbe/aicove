/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Answers read aloud, the way AIcove did it: the voice server is a slynxsys tool (AI → Voice: the
 * VoxCPM2 voice configurator, tool "voice"), started when needed; AIcove only calls its API
 * (Gradio: POST …/gradio_api/call/speak with [text, profile], then the result's event stream, then
 * the WAV it points to). A persona names its voice profile in persona.txt ("voice: Wizard1__en";
 * the profiles are the folders in the tool's voice_profiles). What was said is kept in
 * chats/audio/<key>.mp3 (MP3 through ffmpeg, else the WAV), the key from the voice and the words, so
 * listening again is instant. Played with mpv (else ffplay, else pw-play/paplay for a WAV). */
#define _GNU_SOURCE
#include "voice.h"
#include "md.h"
#include "../settings/tools.h"
#include "../settings/remote.h"
#include "json.h"
#include <dirent.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- the server: the voice tool ---- */
static const char *const KIND[] = { "voice", "tts", "speech", NULL };

/* "voice" itself, else a running one of the kind, else the first (one with an address) */
static int find_voice(Tool *out)
{
    const char *from = sx_setting_get("ai", "voice-from");     /* the chat's dropdown: another machine's */
    if (from && *from && strcmp(from, "here"))
        return remote_helper_tool_on(KIND, from, out);
    static Tool t[TOOL_MAX];
    int nt = tools_load(t, TOOL_MAX), first = -1, running = -1;
    for (int i = 0; i < nt; i++) {
        if (!*t[i].address)
            continue;
        if (!strcmp(t[i].id, "voice")) {
            *out = t[i];
            return 1;
        }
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
    if (k < 0)                      /* none here: another machine's (remote.c), through a tunnel */
        return remote_helper_tool(KIND, out);
    *out = t[k];
    return 1;
}

int voice_profiles(char (*names)[96], int max)
{
    Tool t;
    if (!find_voice(&t) || !*t.folder)
        return 0;
    char dir[700];
    const char *home = getenv("HOME");
    if (t.folder[0] == '~')
        snprintf(dir, sizeof dir, "%s%s/voice_profiles", home ? home : "", t.folder + 1);
    else
        snprintf(dir, sizeof dir, "%s/voice_profiles", t.folder);
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < max) {
        if (e->d_name[0] == '.' || !strstr(e->d_name, "__") || strlen(e->d_name) >= 96)
            continue;
        char p[1000];
        struct stat st;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (stat(p, &st) || !S_ISDIR(st.st_mode))
            continue;
        snprintf(names[n++], 96, "%.95s", e->d_name);
    }
    closedir(d);
    qsort(names, (size_t) n, 96, (int (*)(const void *, const void *)) strcasecmp);
    return n;
}

int voice_available(void)
{
    Tool t;
    return find_voice(&t);
}

/* ---- one saying ---- */
typedef struct {
    SxApp *app;
    char base[300];                 /* the server */
    Tool tool;
    char *spoken, profile[96];
    char file[1300];                /* chats/audio/<key> (no ending) */
    char event[128];
    int ticks;
    void (*done)(const char *file, const char *why, void *data);
    void *data;
} Say;

static void say_end(Say *s, const char *file, const char *why)
{
    s->done(file, why, s->data);
    free(s->spoken);
    free(s);
}

static uint64_t fnv(const char *a, const char *b)
{
    uint64_t h = 1469598103934665603ULL;
    for (const char *p = a; *p; p++)
        h = (h ^ (unsigned char) *p) * 1099511628211ULL;
    h = (h ^ '\n') * 1099511628211ULL;
    for (const char *p = b; *p; p++)
        h = (h ^ (unsigned char) *p) * 1099511628211ULL;
    return h;
}

static int answers(const char *base)
{
    char url[400];
    snprintf(url, sizeof url, "%s/", base);
    char *argv[] = { "curl", "-s", "-o", "/dev/null", "--max-time", "2", url, NULL };
    return sx_run(argv, NULL, NULL, SX_RUN_QUIET, NULL) == 0;
}

static void made_mp3(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    (void) out;
    Say *s = data;
    char wav[1400], mp3[1400], part[1400];
    snprintf(wav, sizeof wav, "%s.wav", s->file);
    snprintf(mp3, sizeof mp3, "%s.mp3", s->file);
    snprintf(part, sizeof part, "%s.part.mp3", s->file);
    if (code == 0 && rename(part, mp3) == 0) {
        unlink(wav);
        say_end(s, mp3, NULL);
    } else {                        /* no MP3: the WAV stays */
        unlink(part);
        say_end(s, wav, NULL);
    }
}

static void fetched_wav(SxApp *app, int code, const char *out, void *data)
{
    (void) out;
    Say *s = data;
    char part[1400], wav[1400];
    snprintf(part, sizeof part, "%s.wav.part", s->file);
    snprintf(wav, sizeof wav, "%s.wav", s->file);
    if (code != 0 || rename(part, wav) != 0) {
        unlink(part);
        say_end(s, NULL, "The voice server's sound didn't come.");
        return;
    }
    char mp3[1400];
    snprintf(mp3, sizeof mp3, "%s.part.mp3", s->file);
    char *argv[] = { "ffmpeg", "-y", "-loglevel", "error", "-i", wav, "-codec:a", "libmp3lame", "-q:a", "4", mp3, NULL };
    if (sx_run_async(app, argv, NULL, NULL, SX_RUN_QUIET, made_mp3, s) < 0)
        say_end(s, wav, NULL);
}

/* the host part of an address ("http://localhost:7872/…" → "localhost:7872") */
static void host_of(const char *url, char *out, size_t n)
{
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    size_t k = strcspn(p, "/");
    snprintf(out, n, "%.*s", (int) k, p);
}

static void got_result(SxApp *app, int code, const char *out, void *data)
{
    Say *s = data;
    if (code != 0 || !out) {
        say_end(s, NULL, "The voice server gave no answer.");
        return;
    }
    /* "event: complete\ndata: [...]" (or "event: error\ndata: …") */
    const char *ev = strstr(out, "event: complete");
    if (!ev) {
        const char *er = strstr(out, "event: error");
        const char *d = er ? strstr(er, "data:") : NULL;
        char why[300];
        snprintf(why, sizeof why, "The voice server failed%s%.200s", d ? ": " : ".", d ? d + 5 : "");
        why[strcspn(why, "\n")] = 0;
        say_end(s, NULL, why);
        return;
    }
    const char *d = strstr(ev, "data:");
    SxJson *j = d ? sx_json_parse(d + 5, strcspn(d + 5, "\n"), NULL) : NULL;
    SxJson *first = j ? sx_json_at(j, 0) : NULL;
    const char *url = sx_json_str(sx_json_get(first, "url"));
    char want[300], got[300];
    host_of(s->base, want, sizeof want);
    host_of(url ? url : "", got, sizeof got);
    /* only from the voice server itself (localhost and 127.0.0.1 are the same here) */
    int same = !strcmp(want, got) ||
               (!strcmp(strchr(want, ':') ? strchr(want, ':') : "", strchr(got, ':') ? strchr(got, ':') : "-") &&
                (!strncmp(got, "127.0.0.1", 9) || !strncmp(got, "localhost", 9)) &&
                (!strncmp(want, "127.0.0.1", 9) || !strncmp(want, "localhost", 9)));
    if (!url || !same) {
        sx_json_free(j);
        say_end(s, NULL, url ? "The voice server pointed somewhere else." : "The voice server sent no sound.");
        return;
    }
    char part[1400], u[2000];
    snprintf(part, sizeof part, "%s.wav.part", s->file);
    snprintf(u, sizeof u, "%s", url);
    sx_json_free(j);
    char *argv[] = { "curl", "-s", "--fail", "--max-time", "120", "-o", part, u, NULL };
    if (sx_run_async(app, argv, NULL, NULL, SX_RUN_QUIET, fetched_wav, s) < 0)
        say_end(s, NULL, "The voice server's sound didn't come.");
}

static void posted(SxApp *app, int code, const char *out, void *data)
{
    Say *s = data;
    SxJson *j = code == 0 && out ? sx_json_parse(out, (size_t) -1, NULL) : NULL;
    const char *ev = sx_json_str(sx_json_get(j, "event_id"));
    if (!ev) {
        sx_json_free(j);
        say_end(s, NULL, "The voice server didn't take it (is it the voice configurator?).");
        return;
    }
    snprintf(s->event, sizeof s->event, "%s", ev);
    sx_json_free(j);
    char url[600];
    snprintf(url, sizeof url, "%s/gradio_api/call/speak/%s", s->base, s->event);
    char *argv[] = { "curl", "-sN", "--max-time", "1800", url, NULL };
    if (sx_run_async(app, argv, NULL, NULL, SX_RUN_QUIET, got_result, s) < 0)
        say_end(s, NULL, "The voice server gave no answer.");
}

static void ask(Say *s)
{
    SxJson *b = sx_json_new_object(), *d = sx_json_new_array();
    sx_json_push(d, sx_json_new_string(s->spoken));
    sx_json_push(d, sx_json_new_string(s->profile));
    sx_json_set(b, "data", d);
    char *body = sx_json_write(b, 0);
    sx_json_free(b);
    char url[400];
    snprintf(url, sizeof url, "%s/gradio_api/call/speak", s->base);
    char *argv[] = { "curl", "-s", "--max-time", "30", "-H", "Content-Type: application/json", "--data-binary", "@-",
                     url, NULL };
    if (!body || sx_run_async(s->app, argv, body, NULL, SX_RUN_QUIET, posted, s) < 0)
        say_end(s, NULL, "The voice server couldn't be asked.");
    free(body);
}

static void wait_server(SxApp *app, void *data)
{
    (void) app;
    Say *s = data;
    if (answers(s->base)) {
        ask(s);
        return;
    }
    if (++s->ticks > 300) {         /* five minutes: it loads its model first */
        say_end(s, NULL, "The voice server didn't start (Settings → Voice).");
        return;
    }
    sx_after(s->app, 1000, wait_server, s);
}

int voice_said(const char *dir, const char *profile, const char *text, char *out, size_t n)
{
    char *spoken = md_plain(text ? text : "");
    if (!spoken)
        return 0;
    uint64_t h = fnv(profile, spoken);
    free(spoken);
    static const char *const EXT[] = { ".mp3", ".wav" };
    for (int k = 0; k < 2; k++) {
        snprintf(out, n, "%s/chats/audio/%016llx%s", dir, (unsigned long long) h, EXT[k]);
        if (access(out, R_OK) == 0)
            return 1;
    }
    return 0;
}

void voice_say(SxApp *app, const char *dir, const char *profile, const char *text,
               void (*done)(const char *file, const char *why, void *data), void *data)
{
    if (!profile || !*profile) {
        done(NULL, "It has no voice (its window: Voice).", data);
        return;
    }
    char have[1400];
    if (voice_said(dir, profile, text, have, sizeof have)) {
        done(have, NULL, data);
        return;
    }
    Say *s = calloc(1, sizeof *s);
    if (!s) {
        done(NULL, "No memory.", data);
        return;
    }
    s->app = app;
    s->done = done;
    s->data = data;
    snprintf(s->profile, sizeof s->profile, "%s", profile);
    s->spoken = md_plain(text ? text : "");
    if (!s->spoken || !*s->spoken) {
        say_end(s, NULL, "Nothing to say in it.");
        return;
    }
    uint64_t h = fnv(profile, s->spoken);
    char audio[1100];
    snprintf(audio, sizeof audio, "%s/chats/audio", dir);
    sx_mkdirs(audio, 0755);
    snprintf(s->file, sizeof s->file, "%s/%016llx", audio, (unsigned long long) h);
    if (!find_voice(&s->tool)) {
        say_end(s, NULL, "No voice server (Settings → Voice).");
        return;
    }
    snprintf(s->base, sizeof s->base, "%s", s->tool.address);
    remote_tool_used(&s->tool);
    size_t bl = strlen(s->base);
    while (bl && s->base[bl - 1] == '/')
        s->base[--bl] = 0;
    if (answers(s->base)) {
        ask(s);
        return;
    }
    static Tool all[TOOL_MAX];
    int na = tools_load(all, TOOL_MAX);
    char msg[300];
    if (!tool_start(all, na, &s->tool, msg, sizeof msg)) {
        say_end(s, NULL, *msg ? msg : "The voice server didn't start.");
        return;
    }
    sx_after(app, 1000, wait_server, s);
}

/* ---- playing ---- */
static pid_t PLAYER;
static void (*PLAY_END)(void *data);
static void *PLAY_DATA;

static void played(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    (void) code;
    (void) out;
    (void) data;
    PLAYER = 0;
    void (*end)(void *) = PLAY_END;
    PLAY_END = NULL;
    if (end)
        end(PLAY_DATA);
}

static int have(const char *prog)
{
    char *argv[] = { "sh", "-c", "command -v \"$0\" >/dev/null", (char *) prog, NULL };
    return sx_run(argv, NULL, NULL, SX_RUN_QUIET, NULL) == 0;
}

int voice_play(SxApp *app, const char *file, void (*end)(void *data), void *data)
{
    voice_stop();
    char f[1400];
    snprintf(f, sizeof f, "%s", file);
    int wav = strlen(f) > 4 && !strcmp(f + strlen(f) - 4, ".wav");
    char *mpv[] = { "mpv", "--no-video", "--really-quiet", f, NULL };
    char *ffplay[] = { "ffplay", "-nodisp", "-autoexit", "-loglevel", "quiet", f, NULL };
    char *pw[] = { "pw-play", f, NULL };
    char *pa[] = { "paplay", f, NULL };
    char **argv = have("mpv") ? mpv : have("ffplay") ? ffplay : wav && have("pw-play") ? pw : wav ? pa : NULL;
    if (!argv)
        return 0;
    PLAY_END = end;
    PLAY_DATA = data;
    PLAYER = sx_run_async(app, argv, NULL, NULL, SX_RUN_QUIET, played, NULL);
    if (PLAYER <= 0) {
        PLAYER = 0;
        PLAY_END = NULL;
        return 0;
    }
    return 1;
}

void voice_stop(void)
{
    if (PLAYER > 0)
        kill(PLAYER, SIGTERM);      /* played() comes when it's gone */
}

int voice_playing(void) { return PLAYER > 0; }
