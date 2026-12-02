/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Other machines' models and AI helpers, as AIcove did it (its launchers.py, server.py).
 *
 * The other machine runs slynx too and answers over ssh:
 *   slynxsys --ai info          what it has: its models (with eyes or not) and AI helpers (pictures,
 *                               voice, search): names, there or not, the port each uses (JSON)
 *   slynxsys --ai start <id>    starts one the slynxsys way (127.0.0.1 there); --keep: no idle stop
 *                               there (the asking machine stops it when it isn't used any more)
 *   slynxsys --ai stop <id>
 *
 * Here: the machines are in ~/.config/slynx/ai "machines" (box, laptop, …: names from ~/.ssh/config, never
 * addresses: they move). What each said is kept in ~/.cache/slynx/remote/<host>.json and shown beside
 * the local ones; it's asked again when a list is opened. ssh only with keys or the agent
 * (BatchMode): never a password question; a machine that doesn't answer in 5 s is "unavailable".
 * Started: there, then a tunnel here (ssh -N -L) on the same port a local one would use, so a
 * program here can't tell the difference; whatever ran here on that port is stopped first. The
 * tunnel's pid, machine and name in ~/.cache/slynx/remote/tunnel-<port>; a watcher beside it stops
 * both (there and here) when nobody used it for the idle minutes (llama.c's idle stop). */
#define _GNU_SOURCE
#include "remote.h"
#include "llama.h"
#include "tools.h"
#include "slynx.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---- which kind a tool is (its id) ---- */
static int tool_kind(const char *id)
{
    static const struct { const char *prefix; int kind; } K[] = {
        { "pictures", RK_PICTURES }, { "image", RK_PICTURES }, { "sd-", RK_PICTURES },
        { "voice", RK_VOICE }, { "tts", RK_VOICE }, { "speech", RK_VOICE }, { "searxng", RK_SEARCH },
    };
    for (size_t i = 0; i < sizeof K / sizeof K[0]; i++)
        if (!strncmp(id, K[i].prefix, strlen(K[i].prefix)))
            return K[i].kind;
    return -1;
}

static const char *const KIND_NAMES[] = { "model", "pictures", "voice", "search" };

static int port_of(const char *address)
{
    const char *c = strrchr(address, ':');
    return c && isdigit((unsigned char) c[1]) ? atoi(c + 1) : 0;
}

/* ---- the machine asked ---- */
char *remote_info_json(void)
{
    SxJson *all = sx_json_new_object(), *items = sx_json_new_array();
    static Launcher l[64];
    int nl = llama_launchers_load(l, 64);
    for (int i = 0; i < nl; i++) {
        if (*l[i].host)             /* another machine's again: not ours to offer */
            continue;
        SxJson *o = sx_json_new_object();
        sx_json_set(o, "id", sx_json_new_string(l[i].id));
        sx_json_set(o, "name", sx_json_new_string(l[i].name));
        sx_json_set(o, "kind", sx_json_new_string("model"));
        sx_json_set(o, "eyes", sx_json_new_bool(*l[i].eyes != 0));
        sx_json_set(o, "present", sx_json_new_bool(l[i].present));
        sx_json_set(o, "port", sx_json_new_int(LLAMA_PORT));
        sx_json_push(items, o);
    }
    static Tool t[TOOL_MAX];
    int nt = tools_load(t, TOOL_MAX);
    for (int i = 0; i < nt; i++) {
        int k = tool_kind(t[i].id), port = port_of(t[i].address);
        if (k < 0 || !port)
            continue;
        SxJson *o = sx_json_new_object();
        sx_json_set(o, "id", sx_json_new_string(t[i].id));
        sx_json_set(o, "name", sx_json_new_string(t[i].title));
        sx_json_set(o, "kind", sx_json_new_string(KIND_NAMES[k]));
        sx_json_set(o, "eyes", sx_json_new_bool(0));
        sx_json_set(o, "present", sx_json_new_bool(*t[i].start != 0));
        sx_json_set(o, "port", sx_json_new_int(port));
        sx_json_push(items, o);
    }
    sx_json_set(all, "items", items);
    char *text = sx_json_write(all, 0);
    sx_json_free(all);
    return text;
}

static int find_launcher(const char *id, Launcher *out)
{
    static Launcher l[64];
    int nl = llama_launchers_load(l, 64);
    for (int i = 0; i < nl; i++)
        if (!strcmp(l[i].id, id) && !*l[i].host) {
            *out = l[i];
            return 1;
        }
    return 0;
}

int remote_local_start(const char *id, int idle, char *msg, int len)
{
    Launcher l;
    if (find_launcher(id, &l)) {
        if (llama_running(NULL, 0)) {          /* one at a time: the one that runs goes first */
            llama_stop(msg, len);
            for (int i = 0; i < 200 && llama_running(NULL, 0); i++)
                usleep(100000);
        }
        llama_idle_watch = idle;
        return llama_start(&l, msg, len);
    }
    static Tool t[TOOL_MAX];
    int nt = tools_load(t, TOOL_MAX);
    for (int i = 0; i < nt; i++)
        if (!strcmp(t[i].id, id)) {
            if (tool_state(&t[i]) >= TOOL_STARTING) {
                snprintf(msg, (size_t) len, "%s runs.", t[i].title);
                return 1;
            }
            return tool_start(t, nt, &t[i], msg, len);
        }
    snprintf(msg, (size_t) len, "No %s here.", id);
    return 0;
}

int remote_local_stop(const char *id, char *msg, int len)
{
    Launcher l;
    if (find_launcher(id, &l))
        return llama_stop(msg, len);
    static Tool t[TOOL_MAX];
    int nt = tools_load(t, TOOL_MAX);
    for (int i = 0; i < nt; i++)
        if (!strcmp(t[i].id, id))
            return tool_stop(&t[i], msg, len);
    snprintf(msg, (size_t) len, "No %s here.", id);
    return 0;
}

/* ---- the asking machine ---- */
static void remote_dir(char *out, size_t n)
{
    const char *c = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    if (c && *c == '/')
        snprintf(out, n, "%s/aicove/remote", c);
    else
        snprintf(out, n, "%s/.cache/aicove/remote", home ? home : "");
}

int remote_machines(char (*hosts)[64], int max)
{
    const char *v = sx_setting_get("ai", "machines");
    char list[512];
    snprintf(list, sizeof list, "%s", v ? v : "");
    int n = 0;
    for (char *save = NULL, *h = strtok_r(list, ", ", &save); h && n < max; h = strtok_r(NULL, ", ", &save)) {
        int ok = 1;                 /* a plain name: letters, digits, . - _ */
        for (const char *c = h; *c && ok; c++)
            ok = isalnum((unsigned char) *c) || strchr(".-_", *c);
        if (ok && *h)
            snprintf(hosts[n++], 64, "%s", h);
    }
    return n;
}

/* ssh to host running AIcove's --ai there (or slynx's settings program, which answers the same); its output into *out; the exit code (255: ssh
 * itself failed) */
static int over_ssh(const char *host, const char *cmd, char **out)
{
    char remote[600];
    snprintf(remote, sizeof remote, "PATH=/usr/local/bin:/usr/bin:/bin:$PATH; if command -v aicove >/dev/null 2>&1; "
                                    "then aicove --ai %s; else slynxsys --ai %s; fi", cmd, cmd);
    char *argv[] = { "ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=5", (char *) host, remote, NULL };
    return sx_run(argv, NULL, NULL, SX_RUN_QUIET, out);
}

static int parse_items(const char *host, const char *json, RemoteItem *items, int max)
{
    SxJson *j = sx_json_parse(json, (size_t) -1, NULL), *arr = sx_json_get(j, "items");
    int n = 0;
    for (int i = 0; i < (int) sx_json_len(arr) && n < max; i++) {
        SxJson *o = sx_json_at(arr, i);
        const char *id = sx_json_str(sx_json_get(o, "id")), *name = sx_json_str(sx_json_get(o, "name")),
                   *kind = sx_json_str(sx_json_get(o, "kind"));
        if (!id || !kind)
            continue;
        RemoteItem *it = &items[n];
        memset(it, 0, sizeof *it);
        snprintf(it->host, sizeof it->host, "%s", host);
        snprintf(it->id, sizeof it->id, "%s", id);
        snprintf(it->name, sizeof it->name, "%s", name ? name : id);
        it->kind = -1;
        for (int k = 0; k < 4; k++)
            if (!strcmp(kind, KIND_NAMES[k]))
                it->kind = k;
        if (it->kind < 0)
            continue;
        it->eyes = sx_json_bool(sx_json_get(o, "eyes"), 0);
        it->present = sx_json_bool(sx_json_get(o, "present"), 0);
        it->port = (int) sx_json_int(sx_json_get(o, "port"), 0);
        if (it->port > 0)
            n++;
    }
    sx_json_free(j);
    return n;
}

void remote_ask_argv(const char *host, char *argv[8], char *buf, size_t n)
{
    snprintf(buf, n, "PATH=/usr/local/bin:/usr/bin:/bin:$PATH; if command -v aicove >/dev/null 2>&1; "
                     "then aicove --ai info; else slynxsys --ai info; fi");
    argv[0] = "ssh";
    argv[1] = "-o";
    argv[2] = "BatchMode=yes";
    argv[3] = "-o";
    argv[4] = "ConnectTimeout=5";
    argv[5] = (char *) host;
    argv[6] = buf;
    argv[7] = NULL;
}

int remote_store(const char *host, int code, const char *out)
{
    char dir[1024], path[1200], okp[1200];
    remote_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/%s.json", dir, host);
    snprintf(okp, sizeof okp, "%s/%s.ok", dir, host);
    sx_mkdirs(dir, 0755);
    int ok = code == 0 && out && *out == '{';
    if (ok) {
        FILE *f = fopen(path, "we");
        if (f) {
            fputs(out, f);
            fclose(f);
        }
    }
    FILE *f = fopen(okp, "we");
    if (f) {
        fputs(ok ? "1\n" : "0\n", f);
        fclose(f);
    }
    return ok;
}

int remote_ask(const char *host, RemoteItem *items, int max)
{
    char dir[1024], path[1200], okp[1200];
    remote_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/%s.json", dir, host);
    snprintf(okp, sizeof okp, "%s/%s.ok", dir, host);
    char *out = NULL;
    int code = over_ssh(host, "info", &out);
    sx_mkdirs(dir, 0755);
    int n = -1;
    if (code == 0 && out && *out == '{') {
        n = parse_items(host, out, items, max);
        FILE *f = fopen(path, "we");
        if (f) {
            fputs(out, f);
            fclose(f);
        }
    }
    FILE *f = fopen(okp, "we");     /* answered or not, the last time */
    if (f) {
        fputs(n >= 0 ? "1\n" : "0\n", f);
        fclose(f);
    }
    sx_run_free(out);
    return n;
}

int remote_available(const char *host)
{
    char dir[1024], okp[1200];
    remote_dir(dir, sizeof dir);
    snprintf(okp, sizeof okp, "%s/%s.ok", dir, host);
    FILE *f = fopen(okp, "re");
    int c = f ? fgetc(f) : '0';
    if (f)
        fclose(f);
    return c == '1';
}

int remote_known(RemoteItem *items, int max)
{
    char hosts[16][64], dir[1024];
    int nh = remote_machines(hosts, 16), n = 0;
    remote_dir(dir, sizeof dir);
    for (int h = 0; h < nh && n < max; h++) {
        char path[1200];
        snprintf(path, sizeof path, "%s/%s.json", dir, hosts[h]);
        FILE *f = fopen(path, "re");
        if (!f)
            continue;
        char *text = NULL;
        size_t cap = 0;
        ssize_t got = getdelim(&text, &cap, '\0', f);
        fclose(f);
        if (got > 0)
            n += parse_items(hosts[h], text, items + n, max - n);
        free(text);
    }
    return n;
}

/* ---- tunnels ---- */
static void tunnel_file(int port, char *out, size_t n)
{
    char dir[1024];
    remote_dir(dir, sizeof dir);
    snprintf(out, n, "%s/tunnel-%d", dir, port);
}

pid_t remote_tunnel(int port, char *host, size_t hn, char *id, size_t in)
{
    char path[1200];
    tunnel_file(port, path, sizeof path);
    FILE *f = fopen(path, "re");
    if (!f)
        return 0;
    int pid = 0;
    char h[64] = "", i[96] = "";
    int got = fscanf(f, "%d %63s %95s", &pid, h, i);
    fclose(f);
    char comm[64] = "", proc[64];
    snprintf(proc, sizeof proc, "/proc/%d/comm", pid);
    FILE *c = got == 3 ? fopen(proc, "re") : NULL;
    if (c) {
        if (fgets(comm, sizeof comm, c))
            comm[strcspn(comm, "\n")] = 0;
        fclose(c);
    }
    if (strcmp(comm, "ssh")) {      /* gone (or another program got its number) */
        unlink(path);
        return 0;
    }
    if (host)
        snprintf(host, hn, "%s", h);
    if (id)
        snprintf(id, in, "%s", i);
    return (pid_t) pid;
}

int remote_stop_port(int port, char *msg, int len)
{
    char host[64], id[96], path[1200];
    pid_t pid = remote_tunnel(port, host, sizeof host, id, sizeof id);
    if (!pid) {
        snprintf(msg, (size_t) len, "Nothing runs there.");
        return 1;
    }
    char cmd[200], *out = NULL;
    snprintf(cmd, sizeof cmd, "stop '%s'", id);
    over_ssh(host, cmd, &out);      /* there first; an unreachable machine ends it itself later */
    sx_run_free(out);
    kill(pid, SIGTERM);
    tunnel_file(port, path, sizeof path);
    unlink(path);
    snprintf(msg, (size_t) len, "Stopped on %s.", host);
    return 1;
}

static void used_file(int port, char *out, size_t n)
{
    const char *c = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    if (port == LLAMA_PORT)         /* models: llama.c's stamp (llama_used) */
        snprintf(out, n, "%s/aicove/llama-used", c && *c == '/' ? c : "");
    else
        snprintf(out, n, "%s/aicove/used-%d", c && *c == '/' ? c : "", port);
    if (!(c && *c == '/')) {
        char tail[200];
        snprintf(tail, sizeof tail, "%s", strstr(out, "/aicove/"));
        snprintf(out, n, "%s/.cache%s", home ? home : "", tail);
    }
}

/* beside the tunnel: when nobody used it for the idle minutes, there and here are stopped */
static void watch_tunnel(int port, pid_t tunnel)
{
    pid_t p = fork();
    if (p != 0) {
        if (p > 0)
            while (waitpid(p, NULL, 0) < 0 && errno == EINTR)
                ;
        return;
    }
    if (fork() != 0)
        _exit(0);
    setsid();
    sx_close_from(0);
    char stamp[1200];
    used_file(port, stamp, sizeof stamp);
    for (;;) {
        sleep(30);
        char host[64], id[96];
        if (remote_tunnel(port, host, sizeof host, id, sizeof id) != tunnel)
            break;                  /* stopped, or another one (with its own watcher) */
        int m = llama_idle_minutes();
        struct stat st;
        if (m <= 0 || stat(stamp, &st) != 0)
            continue;
        if (time(NULL) - st.st_mtime >= (time_t) m * 60) {
            char msg[200];
            remote_stop_port(port, msg, sizeof msg);
            break;
        }
    }
    _exit(0);
}

int remote_start(const RemoteItem *it, char *msg, int len)
{
    /* whatever runs here on that port goes first: a tunnel, a model, a helper */
    char h[64], i[96];
    if (remote_tunnel(it->port, h, sizeof h, i, sizeof i)) {
        if (!strcmp(h, it->host) && !strcmp(i, it->id)) {
            snprintf(msg, (size_t) len, "%s runs.", it->name);
            return 1;
        }
        remote_stop_port(it->port, msg, len);
    }
    if (it->port == LLAMA_PORT && llama_running(NULL, 0)) {
        llama_stop(msg, len);
        for (int k = 0; k < 200 && llama_running(NULL, 0); k++)
            usleep(100000);
    } else if (it->port != LLAMA_PORT) {
        static Tool t[TOOL_MAX];
        int nt = tools_load(t, TOOL_MAX);
        for (int k = 0; k < nt; k++)
            if (port_of(t[k].address) == it->port && tool_state(&t[k]) >= TOOL_STARTING)
                tool_stop(&t[k], msg, len);
    }
    char cmd[200], *out = NULL;
    snprintf(cmd, sizeof cmd, "start --keep '%s'", it->id);
    int code = over_ssh(it->host, cmd, &out);
    if (code != 0) {
        if (code == 255)
            snprintf(msg, (size_t) len, "%s is unavailable.", it->host);
        else
            snprintf(msg, (size_t) len, "%s couldn't start %s: %.200s", it->host, it->name, out ? out : "");
        sx_run_free(out);
        return 0;
    }
    sx_run_free(out);
    /* the tunnel: its own process, its own session */
    char spec[64], dir[1024], path[1200];
    snprintf(spec, sizeof spec, "%d:127.0.0.1:%d", it->port, it->port);
    remote_dir(dir, sizeof dir);
    sx_mkdirs(dir, 0755);
    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC) != 0)
        return 0;
    pid_t p = fork();
    if (p == 0) {
        pid_t q = fork();
        if (q != 0) {               /* tells the grandchild's pid, then goes */
            if (write(pfd[1], &q, sizeof q) != (ssize_t) sizeof q) {
                /* the pid file stays empty: the tunnel isn't known */
            }
            _exit(0);
        }
        setsid();
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) {
            dup2(dn, 0);
            dup2(dn, 1);
            dup2(dn, 2);
        }
        sx_close_from(3);
        execlp("ssh", "ssh", "-N", "-o", "BatchMode=yes", "-o", "ExitOnForwardFailure=yes", "-o",
               "ServerAliveInterval=30", "-L", spec, it->host, (char *) NULL);
        _exit(127);
    }
    close(pfd[1]);
    pid_t tunnel = 0;
    if (read(pfd[0], &tunnel, sizeof tunnel) != (ssize_t) sizeof tunnel)
        tunnel = 0;
    close(pfd[0]);
    while (p > 0 && waitpid(p, NULL, 0) < 0 && errno == EINTR)
        ;
    if (tunnel <= 0) {
        snprintf(msg, (size_t) len, "The tunnel to %s didn't start.", it->host);
        return 0;
    }
    tunnel_file(it->port, path, sizeof path);
    FILE *f = fopen(path, "we");
    if (f) {
        fprintf(f, "%d %s %s\n", (int) tunnel, it->host, it->id);
        fclose(f);
    }
    char stamp[1200];               /* just started: it counts as used */
    used_file(it->port, stamp, sizeof stamp);
    sx_mkdirs_for(stamp, 0755);
    int fd = open(stamp, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    if (fd >= 0) {
        futimens(fd, NULL);
        close(fd);
    }
    watch_tunnel(it->port, tunnel);
    snprintf(msg, (size_t) len, "%s starts on %s.", it->name, it->host);
    return 1;
}
