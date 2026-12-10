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
#include <glob.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdint.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---- which kind a tool is (its id) ---- */
static int tool_kind(const char *id)
{
    static const struct { const char *prefix; int kind; } K[] = {
        { "pictures", RK_PICTURES }, { "image", RK_PICTURES }, { "sd-", RK_PICTURES },
        { "voice", RK_VOICE }, { "tts", RK_VOICE }, { "speech", RK_VOICE }, { "searxng", RK_SEARCH },
        { "whisper", RK_LISTEN }, { "listen", RK_LISTEN }, { "stt", RK_LISTEN },
    };
    for (size_t i = 0; i < sizeof K / sizeof K[0]; i++)
        if (!strncmp(id, K[i].prefix, strlen(K[i].prefix)))
            return K[i].kind;
    return -1;
}

static const char *const KIND_NAMES[RK_KINDS] = { "model", "pictures", "voice", "search", "listen" };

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
    /* what keeps its models from running, in words the asking machine shows as they are */
    SxJson *problems = sx_json_new_array();
    char p[1024], line[1300];
    llama_server_path(p, sizeof p);
    if (!*p)
        sx_json_push(problems, sx_json_new_string("llama-server isn't found there (Settings → Models there)"));
    llama_models_dir(p, sizeof p);
    struct stat st;
    if (nl && (stat(p, &st) != 0 || !S_ISDIR(st.st_mode))) {
        snprintf(line, sizeof line, "its models folder %s isn't there (Settings → Models there)", p);
        sx_json_push(problems, sx_json_new_string(line));
    }
    sx_json_set(all, "problems", problems);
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
        for (int k = 0; k < RK_KINDS; k++)
            if (!strcmp(kind, KIND_NAMES[k]))
                it->kind = k;
        if (it->kind < 0)
            continue;
        it->eyes = sx_json_bool(sx_json_get(o, "eyes"), 0);
        it->present = sx_json_bool(sx_json_get(o, "present"), 0);
        it->port = (int) sx_json_int(sx_json_get(o, "port"), 0);
        it->fixed = sx_json_bool(sx_json_get(o, "fixed"), 0);
        const char *serve = sx_json_str(sx_json_get(o, "serve"));
        snprintf(it->serve, sizeof it->serve, "%s", serve ? serve : "");
        if (it->port > 0)
            n++;
    }
    sx_json_free(j);
    return n;
}

/* what the other machine is asked, in one ssh call: AIcove's (or slynx's) answer when either is
 * there and answers as it should (an old AIcove in Python doesn't: then the next; else an empty
 * one, "bare"), then the ports something listens on, then the models of the
 * servers on the ports text models use (their /v1/models) */
static const char ASK[] =
    "PATH=/usr/local/bin:/usr/bin:/bin:$PATH; o=; "
    "command -v aicove >/dev/null 2>&1 && o=$(aicove --ai info 2>/dev/null); "
    "case \"$o\" in {*) ;; *) o=; command -v slynxsys >/dev/null 2>&1 && o=$(slynxsys --ai info 2>/dev/null);; esac; "
    "case \"$o\" in {*) echo \"$o\";; *) echo '{\"items\":[],\"bare\":true}';; esac; "
    "echo '#ports'; "
    "p=$( (ss -ltnH 2>/dev/null || netstat -ltn 2>/dev/null) | awk '{print $4}' | sed 's/.*://' | sort -un | tr '\\n' ' '); "
    "echo \" $p\"; "
    "for q in 8080 1234 11434; do case \" $p \" in *\" $q \"*) echo \"#models $q\"; "
    "curl -s -m 2 http://127.0.0.1:$q/v1/models 2>/dev/null | tr '\\n' ' '; echo;; esac; done";

void remote_ask_argv(const char *host, char *argv[8], char *buf, size_t n)
{
    snprintf(buf, n, "%s", ASK);
    argv[0] = "ssh";
    argv[1] = "-o";
    argv[2] = "BatchMode=yes";
    argv[3] = "-o";
    argv[4] = "ConnectTimeout=5";
    argv[5] = (char *) host;
    argv[6] = buf;
    argv[7] = NULL;
}

/* the JSON in what came back (ssh may say something before it: "Warning: Permanently added …") */
static const char *json_in(const char *out)
{
    if (!out)
        return NULL;
    if (*out == '{')
        return out;
    const char *j = strstr(out, "\n{");
    return j ? j + 1 : NULL;
}

/* why a machine didn't answer, in a few words (ssh's last line, or what's missing there) */
static void why_of(int code, const char *out, char *why, size_t n)
{
    char last[300] = "";
    for (const char *l = out ? out : ""; *l;) {
        const char *e = strchr(l, '\n');
        size_t len = e ? (size_t) (e - l) : strlen(l);
        if (len && strncmp(l, "Warning:", 8))
            snprintf(last, sizeof last, "%.*s", (int) (len < 299 ? len : 299), l);
        l = e ? e + 1 : l + len;
    }
    if (out && strstr(out, "command not found") && code != 255)
        snprintf(why, n, "neither AIcove nor slynx is installed there");
    else if (code == 255 && strstr(last, "Permission denied"))
        snprintf(why, n, "ssh needs a key for it (a password doesn't do): %s", last);
    else if (code == 255 && *last)
        snprintf(why, n, "%s", last);
    else if (code == 255)
        snprintf(why, n, "ssh couldn't reach it");
    else
        snprintf(why, n, "it answered, but not as AIcove does (%d): %s", code, *last ? last : "nothing");
}

static void host_file(const char *host, const char *ext, char *out, size_t n)
{
    char dir[1024];
    remote_dir(dir, sizeof dir);
    snprintf(out, n, "%s/%s.%s", dir, host, ext);
}

/* ---- servers that run there by themselves, on the ports such servers use ---- */
static const struct { int port, kind; const char *id, *name; } SERVERS[] = {
    { 8080, RK_MODEL, "model", "llama-server" },
    { 1234, RK_MODEL, "model", "LM Studio" },
    { 11434, RK_MODEL, "model", "Ollama" },
    { 7860, RK_PICTURES, "pictures", "AUTOMATIC1111 / Forge / sd-server" },
    { 7872, RK_VOICE, "voice", "voxcpm-voices" },
    { 8888, RK_SEARCH, "searxng", "SearXNG" },
    { 7880, RK_LISTEN, "listen", "whisper-server" },
};

/* one line of what came back after its marker ("#ports", "#models 8080"), malloc'd; NULL none */
static char *section(const char *out, const char *marker)
{
    size_t ml = strlen(marker);
    for (const char *l = out; l && *l;) {
        const char *e = strchr(l, '\n');
        if (!strncmp(l, marker, ml) && (l[ml] == '\n' || l[ml] == 0) && e) {
            const char *v = e + 1, *ve = strchr(v, '\n');
            return strndup(v, ve ? (size_t) (ve - v) : strlen(v));
        }
        l = e ? e + 1 : NULL;
    }
    return NULL;
}

static SxJson *server_item(const char *id, const char *name, int kind, int port, const char *serve)
{
    static const char *const KINDS[RK_KINDS] = { "model", "pictures", "voice", "search", "listen" };
    SxJson *o = sx_json_new_object();
    sx_json_set(o, "id", sx_json_new_string(id));
    sx_json_set(o, "name", sx_json_new_string(name));
    sx_json_set(o, "kind", sx_json_new_string(KINDS[kind]));
    sx_json_set(o, "eyes", sx_json_new_bool(0));
    sx_json_set(o, "present", sx_json_new_bool(1));
    sx_json_set(o, "port", sx_json_new_int(port));
    sx_json_set(o, "fixed", sx_json_new_bool(1));
    sx_json_set(o, "serve", sx_json_new_string(serve));
    return o;
}

/* the machine's answer, with the servers it runs by itself added: written whole (malloc'd), NULL
 * when there was no answer */
static char *with_servers(const char *out)
{
    const char *json = json_in(out);
    if (!json)
        return NULL;
    const char *end = strstr(json, "\n#ports");
    char *own = strndup(json, end ? (size_t) (end - json) : strlen(json));
    SxJson *all = sx_json_parse(own, (size_t) -1, NULL);
    free(own);
    if (!all)
        return NULL;
    SxJson *items = sx_json_get(all, "items");
    if (!items) {
        items = sx_json_new_array();
        sx_json_set(all, "items", items);
    }
    int bare = sx_json_bool(sx_json_get(all, "bare"), 0), added = 0;
    char *ports = section(out, "#ports");
    for (size_t k = 0; ports && k < sizeof SERVERS / sizeof SERVERS[0]; k++) {
        char want[16];
        snprintf(want, sizeof want, " %d ", SERVERS[k].port);
        char padded[4200];
        snprintf(padded, sizeof padded, " %s ", ports);
        if (!strstr(padded, want))
            continue;               /* nothing listens there */
        int used = 0;               /* AIcove there names it already (its model, its helper) */
        for (int i = 0; i < (int) sx_json_len(items) && !used; i++) {
            SxJson *o = sx_json_at(items, i);
            const char *kind = sx_json_str(sx_json_get(o, "kind"));
            used = sx_json_int(sx_json_get(o, "port"), 0) == SERVERS[k].port &&
                   (SERVERS[k].kind != RK_MODEL || (kind && !strcmp(kind, "model")));
        }
        if (used && !bare)
            continue;
        char id[96], name[200];
        if (SERVERS[k].kind == RK_MODEL) {
            char marker[32];
            snprintf(marker, sizeof marker, "#models %d", SERVERS[k].port);
            char *ml = section(out, marker);
            SxJson *m = ml ? sx_json_parse(ml, (size_t) -1, NULL) : NULL, *data = sx_json_get(m, "data");
            int nm = (int) sx_json_len(data);
            for (int i = 0; i < nm && i < 12; i++) {    /* each model it serves (Ollama, LM Studio: several) */
                const char *mid = sx_json_str(sx_json_get(sx_json_at(data, i), "id"));
                if (!mid || !*mid)
                    continue;
                const char *base = strrchr(mid, '/');
                snprintf(id, sizeof id, "model-port-%d-%d", SERVERS[k].port, i);
                snprintf(name, sizeof name, "%.120s (%s)", base ? base + 1 : mid, SERVERS[k].name);
                sx_json_push(items, server_item(id, name, RK_MODEL, SERVERS[k].port, mid));
                added++;
            }
            /* no list of models: not a model server (a web app on 8080 …), or no curl there to ask it */
            sx_json_free(m);
            free(ml);
        } else {
            snprintf(id, sizeof id, "%s-port-%d", SERVERS[k].id, SERVERS[k].port);
            snprintf(name, sizeof name, "%s (running)", SERVERS[k].name);
            sx_json_push(items, server_item(id, name, SERVERS[k].kind, SERVERS[k].port, ""));
            added++;
        }
    }
    free(ports);
    if (bare && !added) {
        SxJson *problems = sx_json_get(all, "problems");
        if (!problems) {
            problems = sx_json_new_array();
            sx_json_set(all, "problems", problems);
        }
        sx_json_push(problems, sx_json_new_string("neither AIcove nor slynx is there, and no server runs on the ports "
                                                  "such servers use (llama-server 8080, LM Studio 1234, Ollama 11434, "
                                                  "Forge or sd-server 7860, voxcpm-voices 7872, SearXNG 8888)"));
    }
    char *text = sx_json_write(all, 0);
    sx_json_free(all);
    return text;
}

int remote_store(const char *host, int code, const char *out)
{
    char dir[1024], path[1200];
    remote_dir(dir, sizeof dir);
    sx_mkdirs(dir, 0755);
    char *json = code == 0 ? with_servers(out) : NULL;
    int ok = json != NULL;
    if (ok) {
        host_file(host, "json", path, sizeof path);
        FILE *f = fopen(path, "we");
        if (f) {
            fputs(json, f);
            fclose(f);
        }
    }
    free(json);
    host_file(host, "ok", path, sizeof path);
    FILE *f = fopen(path, "we");
    if (f) {
        fputs(ok ? "1\n" : "0\n", f);
        fclose(f);
    }
    host_file(host, "why", path, sizeof path);
    if (ok) {
        unlink(path);
    } else if ((f = fopen(path, "we"))) {
        char why[400];
        why_of(code, out, why, sizeof why);
        fprintf(f, "%s\n", why);
        fclose(f);
    }
    return ok;
}

int remote_ask(const char *host, RemoteItem *items, int max)
{
    char *argv[8], buf[1024], *out = NULL;
    remote_ask_argv(host, argv, buf, sizeof buf);
    int code = sx_run(argv, NULL, NULL, SX_RUN_STDERR, &out);
    int n = -1;
    if (remote_store(host, code, out))
        n = remote_known_host(host, items, max);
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

/* one machine's, as it said the last time it was asked (in use or not) */
int remote_known_host(const char *host, RemoteItem *items, int max)
{
    char dir[1024], path[1200];
    remote_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/%s.json", dir, host);
    FILE *f = fopen(path, "re");
    if (!f)
        return 0;
    char *text = NULL;
    size_t cap = 0;
    ssize_t got = getdelim(&text, &cap, '\0', f);
    fclose(f);
    int n = got > 0 ? parse_items(host, text, items, max) : 0;
    free(text);
    return n;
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
/* where another machine's thing is reached here: a model on llama-server's own port (one model runs
 * at a time, chat programs look there); a helper on a port of its own, the same every time for
 * that machine and helper, so this machine's own image server (7860) and the other's (2xx60) can
 * run side by side */
int remote_local_port(const RemoteItem *it)
{
    if (it->kind == RK_MODEL)       /* where chat programs look, whatever port it has there (1234, 11434 …) */
        return LLAMA_PORT;
    unsigned h = 5381;
    for (const char *c = it->host; *c; c++)
        h = h * 33 + (unsigned char) *c;
    return 20000 + (int) (h % 400) * 100 + it->port % 100;
}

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
    if (!strstr(id, "-port-"))      /* a server that runs there by itself stays running there */
        over_ssh(host, cmd, &out);  /* there first; an unreachable machine ends it itself later */
    sx_run_free(out);
    kill(pid, SIGTERM);
    tunnel_file(port, path, sizeof path);
    unlink(path);
    char served[1300];
    snprintf(served, sizeof served, "%s.model", path);
    unlink(served);
    snprintf(msg, (size_t) len, strstr(id, "-port-") ? "The tunnel to %s is closed." : "Stopped on %s.", host);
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
    int local = remote_local_port(it);
    if (remote_tunnel(local, h, sizeof h, i, sizeof i)) {
        if (!strcmp(h, it->host) && !strcmp(i, it->id)) {
            snprintf(msg, (size_t) len, "%s runs.", it->name);
            return 1;
        }
        remote_stop_port(local, msg, len);
    }
    if (it->kind == RK_MODEL && llama_running(NULL, 0)) {     /* one model at a time: ours goes first */
        llama_stop(msg, len);
        for (int k = 0; k < 200 && llama_running(NULL, 0); k++)
            usleep(100000);
    }
    char cmd[200], *out = NULL;
    snprintf(cmd, sizeof cmd, "start --keep '%s'", it->id);
    int code = it->fixed ? 0 : over_ssh(it->host, cmd, &out);     /* it runs there by itself: the tunnel only */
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
    /* 127.0.0.1 only: taken there, it fails (not half-working on ::1 beside someone else's server) */
    snprintf(spec, sizeof spec, "127.0.0.1:%d:127.0.0.1:%d", local, it->port);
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
    /* did it hold? ssh opens the port after logging in (a second or so); ExitOnForwardFailure ends it
     * when the port is taken here */
    int up = 0;
    for (int k = 0; k < 100 && !up; k++) {
        usleep(100000);
        if (kill(tunnel, 0) != 0)
            break;
        int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t) local) };
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        up = fd >= 0 && connect(fd, (struct sockaddr *) &a, sizeof a) == 0;
        if (fd >= 0)
            close(fd);
    }
    if (!up) {
        if (kill(tunnel, 0) == 0)
            kill(tunnel, SIGTERM);
        snprintf(msg, (size_t) len, "The tunnel to %s didn't open (port %d here taken?).", it->host, local);
        return 0;
    }
    tunnel_file(local, path, sizeof path);
    FILE *f = fopen(path, "we");
    if (f) {
        fprintf(f, "%d %s %s\n", (int) tunnel, it->host, it->id);
        fclose(f);
    }
    char served[1300];              /* the model name its server wants in a request */
    snprintf(served, sizeof served, "%s.model", path);
    if (*it->serve && (f = fopen(served, "we"))) {
        fprintf(f, "%s\n", it->serve);
        fclose(f);
    } else {
        unlink(served);
    }
    char stamp[1200];               /* just started: it counts as used */
    used_file(local, stamp, sizeof stamp);
    sx_mkdirs_for(stamp, 0755);
    int fd = open(stamp, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    if (fd >= 0) {
        futimens(fd, NULL);
        close(fd);
    }
    watch_tunnel(local, tunnel);
    snprintf(msg, (size_t) len, "%s starts on %s.", it->name, it->host);
    return 1;
}

/* ---- what the Machines tab shows ---- */
int remote_why(const char *host, char *out, size_t n)
{
    char path[1200];
    host_file(host, "why", path, sizeof path);
    *out = 0;
    FILE *f = fopen(path, "re");
    if (!f)
        return 0;
    if (fgets(out, (int) n, f))
        out[strcspn(out, "\n")] = 0;
    fclose(f);
    return *out != 0;
}

int remote_problems(const char *host, char (*out)[300], int max)
{
    char path[1200];
    host_file(host, "json", path, sizeof path);
    FILE *f = fopen(path, "re");
    if (!f)
        return 0;
    char *text = NULL;
    size_t cap = 0;
    ssize_t got = getdelim(&text, &cap, '\0', f);
    fclose(f);
    int n = 0;
    if (got > 0) {
        SxJson *j = sx_json_parse(text, (size_t) -1, NULL), *arr = sx_json_get(j, "problems");
        for (int i = 0; i < (int) sx_json_len(arr) && n < max; i++) {
            const char *s = sx_json_str(sx_json_at(arr, i));
            if (s)
                snprintf(out[n++], 300, "%s", s);
        }
        sx_json_free(j);
    }
    free(text);
    return n;
}

int remote_asked(const char *host)
{
    char path[1200];
    host_file(host, "ok", path, sizeof path);
    return access(path, F_OK) == 0;
}

/* one file of ssh's settings, and the ones it Includes */
static void ssh_read(const char *path, SshHost *h, int *n, int max, int depth)
{
    FILE *f = fopen(path, "re");
    if (!f)
        return;
    const char *home = getenv("HOME");
    char line[1024];
    int first = *n, last = *n;      /* the hosts of the block being read */
    while (fgets(line, sizeof line, f)) {
        char *s = line;
        while (isspace((unsigned char) *s))
            s++;
        if (!*s || *s == '#')
            continue;
        char *k = s;
        while (*s && !isspace((unsigned char) *s) && *s != '=')
            s++;
        if (*s)
            *s++ = 0;
        while (isspace((unsigned char) *s) || *s == '=')
            s++;
        s[strcspn(s, "\r\n")] = 0;
        if (!strcasecmp(k, "Host")) {
            first = last = *n;
            for (char *save = NULL, *w = strtok_r(s, " \t", &save); w; w = strtok_r(NULL, " \t", &save)) {
                if (strpbrk(w, "*?!") || *n >= max)
                    continue;               /* patterns aren't machines */
                int dup = 0;
                for (int i = 0; i < *n && !dup; i++)
                    dup = !strcmp(h[i].name, w);
                if (dup)
                    continue;
                memset(&h[*n], 0, sizeof h[*n]);
                snprintf(h[*n].name, sizeof h[0].name, "%s", w);
                (*n)++;
            }
            last = *n;
        } else if (!strcasecmp(k, "Match")) {
            first = last = *n;              /* not a machine of its own */
        } else if (!strcasecmp(k, "HostName")) {
            for (int i = first; i < last; i++)
                if (!*h[i].address)
                    snprintf(h[i].address, sizeof h[0].address, "%.127s", s);
        } else if (!strcasecmp(k, "User")) {
            for (int i = first; i < last; i++)
                if (!*h[i].user)
                    snprintf(h[i].user, sizeof h[0].user, "%.63s", s);
        } else if (!strcasecmp(k, "Include") && depth < 4) {
            for (char *save = NULL, *w = strtok_r(s, " \t", &save); w; w = strtok_r(NULL, " \t", &save)) {
                char pat[1100];
                if (*w == '~')
                    snprintf(pat, sizeof pat, "%s%s", home ? home : "", w + 1);
                else if (*w == '/')
                    snprintf(pat, sizeof pat, "%s", w);
                else
                    snprintf(pat, sizeof pat, "%s/.ssh/%s", home ? home : "", w);
                glob_t g;
                if (glob(pat, 0, NULL, &g) == 0)
                    for (size_t i = 0; i < g.gl_pathc; i++)
                        ssh_read(g.gl_pathv[i], h, n, max, depth + 1);
                globfree(&g);
            }
            first = last = *n;
        }
    }
    fclose(f);
}

/* git's hosts are in many ssh settings, but they aren't machines to run anything on */
static int code_host(const SshHost *h)
{
    static const char *const CODE[] = { "github.com", "gitlab.com", "bitbucket.org", "codeberg.org",
                                        "ssh.dev.azure.com", "git.sr.ht", NULL };
    const char *a = *h->address ? h->address : h->name;
    for (int i = 0; CODE[i]; i++)
        if (!strcasecmp(a, CODE[i]) || !strcasecmp(h->name, CODE[i]))
            return 1;
    return 0;
}

int remote_ssh_hosts(SshHost *h, int max)
{
    const char *home = getenv("HOME");
    char path[1024];
    snprintf(path, sizeof path, "%s/.ssh/config", home ? home : "");
    int n = 0, k = 0;
    ssh_read(path, h, &n, max, 0);
    for (int i = 0; i < n; i++)
        if (!code_host(&h[i]))
            h[k++] = h[i];
    return k;
}

int remote_use(SxApp *app, const char *host, int on)
{
    char hosts[16][64], list[1100] = "";
    int n = remote_machines(hosts, 16), had = 0;
    for (int i = 0; i < n; i++) {
        if (!strcmp(hosts[i], host)) {
            had = 1;
            if (!on)
                continue;
        }
        snprintf(list + strlen(list), sizeof list - strlen(list), "%s%s", *list ? ", " : "", hosts[i]);
    }
    if (on && !had && n < 16)
        snprintf(list + strlen(list), sizeof list - strlen(list), "%s%s", *list ? ", " : "", host);
    sx_setting_put("ai", "machines", list);
    return sx_settings_save(app, "ai");
}

/* ---- another machine's helper as one of our tools ---- */
int remote_helper_tool(const char *const *prefixes, Tool *out)
{
    return remote_helper_tool_on(prefixes, NULL, out);
}

int remote_helper_tool_on(const char *const *prefixes, const char *host, Tool *out)
{
    static RemoteItem it[REMOTE_MAX];
    int n = remote_known(it, REMOTE_MAX), pick = -1;
    for (int i = 0; i < n; i++) {
        if (it[i].kind == RK_MODEL || !it[i].present || !remote_available(it[i].host))
            continue;
        if (host && strcmp(it[i].host, host))
            continue;
        int is = 0;
        for (int k = 0; prefixes[k] && !is; k++)
            is = !strncmp(it[i].id, prefixes[k], strlen(prefixes[k]));
        if (!is)
            continue;
        char h[64], id[96];             /* the one whose tunnel runs first */
        if (remote_tunnel(remote_local_port(&it[i]), h, sizeof h, id, sizeof id) && !strcmp(h, it[i].host) &&
            !strcmp(id, it[i].id)) {
            pick = i;
            break;
        }
        if (pick < 0)
            pick = i;
    }
    if (pick < 0)
        return 0;
    memset(out, 0, sizeof *out);
    snprintf(out->id, sizeof out->id, "%s", it[pick].id);
    snprintf(out->title, sizeof out->title, "%.100s (%.20s)", it[pick].name, it[pick].host);
    snprintf(out->address, sizeof out->address, "http://127.0.0.1:%d", remote_local_port(&it[pick]));
    snprintf(out->remote, sizeof out->remote, "%s", it[pick].host);
    return 1;
}

int remote_find(const char *host, const char *id, RemoteItem *out)
{
    static RemoteItem it[REMOTE_MAX];
    int n = remote_known(it, REMOTE_MAX);
    for (int i = 0; i < n; i++)
        if (!strcmp(it[i].host, host) && !strcmp(it[i].id, id)) {
            *out = it[i];
            return 1;
        }
    return 0;
}

int remote_runs(const RemoteItem *it)
{
    char h[64], id[96];
    return remote_tunnel(remote_local_port(it), h, sizeof h, id, sizeof id) && !strcmp(h, it->host) &&
           !strcmp(id, it->id);
}

void remote_used(int local)
{
    char stamp[1200];
    used_file(local, stamp, sizeof stamp);
    sx_mkdirs_for(stamp, 0755);
    int fd = open(stamp, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    if (fd >= 0) {
        futimens(fd, NULL);
        close(fd);
    }
}

void remote_tool_used(const Tool *t)
{
    if (*t->remote)
        remote_used(port_of(t->address));
}

int remote_helper_hosts(const char *const *prefixes, char (*hosts)[64], int max)
{
    static RemoteItem it[REMOTE_MAX];
    int n = remote_known(it, REMOTE_MAX), nh = 0;
    for (int i = 0; i < n && nh < max; i++) {
        if (it[i].kind == RK_MODEL || !it[i].present || !remote_available(it[i].host))
            continue;
        int is = 0, dup = 0;
        for (int k = 0; prefixes[k] && !is; k++)
            is = !strncmp(it[i].id, prefixes[k], strlen(prefixes[k]));
        for (int k = 0; k < nh && !dup; k++)
            dup = !strcmp(hosts[k], it[i].host);
        if (is && !dup)
            snprintf(hosts[nh++], 64, "%s", it[i].host);
    }
    return nh;
}

int remote_served_model(char *out, size_t n)
{
    *out = 0;
    if (!remote_tunnel(LLAMA_PORT, NULL, 0, NULL, 0))
        return 0;
    char path[1200], served[1300];
    tunnel_file(LLAMA_PORT, path, sizeof path);
    snprintf(served, sizeof served, "%s.model", path);
    FILE *f = fopen(served, "re");
    if (f) {
        if (fgets(out, (int) n, f))
            out[strcspn(out, "\n")] = 0;
        fclose(f);
    }
    return 1;
}
