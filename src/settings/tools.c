/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Tools: slynx's own, read and run here:
 *
 *   ~/.config/slynx/tools/<id>.txt      name, description, group, start, stop, folder, address,
 *                                       terminal, not_with, stop_everything, not_with_model,
 *                                       button: Label | command; lines we don't know are kept
 *                                       as they are
 *   ~/.cache/slynx/tools/<id>.pid|log   a tool with a start and no stop is kept running by us:
 *                                       its own session (setsid), its pid and its output there
 *
 * Running or not: kept ones by their pid (still the leader of its session), anything with an
 * address by whether it answers there; with neither there's no telling. */
#define _GNU_SOURCE
#include "tools.h"
#include "llama.h"
#include "remote.h"
#include "slynx.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *home(void)
{
    const char *h = getenv("HOME");
    return h ? h : ".";
}

const char *tools_dir(void)
{
    static char d[1024];
    sx_config_path("slynx/tools", d, sizeof d);
    return d;
}

static const char *run_dir(void)
{
    static char d[1024];
    const char *c = getenv("XDG_CACHE_HOME");
    if (c && *c == '/')
        snprintf(d, sizeof d, "%s/aicove/tools", c);
    else
        snprintf(d, sizeof d, "%s/.cache/aicove/tools", home());
    return d;
}

static int yes(const char *v)
{
    return !strcasecmp(v, "yes") || !strcmp(v, "true") || !strcmp(v, "1");
}

static int read_tool(const char *path, Tool *t)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    char line[2048];
    while (fgets(line, sizeof line, f)) {
        char *colon = strchr(line, ':');
        if (line[0] == '#') {           /* a comment: kept, as it is */
            size_t used = strlen(t->extra);
            snprintf(t->extra + used, sizeof t->extra - used, "%s%s", line, strchr(line, '\n') ? "" : "\n");
            continue;
        }
        if (!colon)
            continue;
        *colon = 0;
        char *k = line, *v = colon + 1;
        sx_trim(k);
        sx_trim(v);
        if (!strcmp(k, "name")) snprintf(t->title, sizeof t->title, "%s", v);
        else if (!strcmp(k, "description")) snprintf(t->desc, sizeof t->desc, "%s", v);
        else if (!strcmp(k, "group")) snprintf(t->group, sizeof t->group, "%s", v);
        else if (!strcmp(k, "start")) snprintf(t->start, sizeof t->start, "%s", v);
        else if (!strcmp(k, "stop")) snprintf(t->stop, sizeof t->stop, "%s", v);
        else if (!strcmp(k, "folder")) snprintf(t->folder, sizeof t->folder, "%s", v);
        else if (!strcmp(k, "address")) snprintf(t->address, sizeof t->address, "%s", v);
        else if (!strcmp(k, "terminal")) t->terminal = yes(v);
        else if (!strcmp(k, "not_with")) snprintf(t->not_with, sizeof t->not_with, "%s", v);
        else if (!strcmp(k, "stop_everything")) t->stop_all = yes(v);
        else if (!strcmp(k, "not_with_model")) t->not_with_model = yes(v);
        else if (!strcmp(k, "button") && t->n_buttons < TOOL_BUTTONS && strchr(v, '|')) {
            char *bar = strchr(v, '|');
            *bar = 0;
            char *label = v, *cmd = bar + 1;
            sx_trim(label);
            sx_trim(cmd);
            snprintf(t->button_label[t->n_buttons], sizeof t->button_label[0], "%s", label);
            snprintf(t->button_cmd[t->n_buttons], sizeof t->button_cmd[0], "%s", cmd);
            t->n_buttons++;
        } else {                        /* not ours (or one button too many): back as it was */
            size_t used = strlen(t->extra);
            snprintf(t->extra + used, sizeof t->extra - used, "%s: %s\n", k, v);
        }
    }
    fclose(f);
    if (!*t->group)
        snprintf(t->group, sizeof t->group, "Other");
    if (!*t->title)
        snprintf(t->title, sizeof t->title, "%s", t->id);
    return *t->start || *t->address || t->n_buttons;
}

static int by_group(const void *a, const void *b)
{
    const Tool *x = a, *y = b;
    int g = strcasecmp(x->group, y->group);
    return g ? g : strcasecmp(x->title, y->title);
}

int tools_load(Tool *t, int max)
{
    DIR *d = opendir(tools_dir());
    if (!d)
        return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < max) {
        size_t l = strlen(e->d_name);
        if (e->d_name[0] == '.' || l < 5 || strcmp(e->d_name + l - 4, ".txt"))
            continue;
        memset(&t[n], 0, sizeof t[n]);
        snprintf(t[n].id, sizeof t[n].id, "%.*s", (int) (l - 4), e->d_name);
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", tools_dir(), e->d_name);
        if (read_tool(path, &t[n]))
            n++;
    }
    closedir(d);
    qsort(t, (size_t) n, sizeof *t, by_group);
    return n;
}

/* ---- running or not ---- */
static int kept(const Tool *t)
{
    return *t->start && !*t->stop;
}

static void where(const Tool *t, char *host, size_t hn, char *port, size_t pn)
{
    *host = *port = 0;
    const char *a = t->address, *s = strstr(a, "://");
    int https = !strncmp(a, "https:", 6);
    if (s)
        a = s + 3;
    size_t end = strcspn(a, "/?#");
    char hp[256];
    snprintf(hp, sizeof hp, "%.*s", (int) end, a);
    char *colon = strrchr(hp, ':');
    if (colon && !strchr(hp, ']')) {
        *colon = 0;
        snprintf(port, pn, "%s", colon + 1);
    } else {
        snprintf(port, pn, "%s", https ? "443" : "80");
    }
    snprintf(host, hn, "%s", *hp ? hp : "localhost");
}

/* something answers there (a TCP connect, at most 300 ms): by its name, "localhost" may be IPv6 only */
static int answers(const Tool *t)
{
    if (!*t->address)
        return 0;
    char host[256], port[16];
    where(t, host, sizeof host, port, sizeof port);
    struct addrinfo hints = { .ai_socktype = SOCK_STREAM }, *res = NULL;
    if (getaddrinfo(host, port, &hints, &res) != 0)
        return 0;
    int ok = 0;
    for (struct addrinfo *r = res; r && !ok; r = r->ai_next) {
        int fd = socket(r->ai_family, r->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, r->ai_protocol);
        if (fd < 0)
            continue;
        if (connect(fd, r->ai_addr, r->ai_addrlen) == 0) {
            ok = 1;
        } else if (errno == EINPROGRESS) {
            struct pollfd p = { fd, POLLOUT, 0 };
            int err = 0;
            socklen_t el = sizeof err;
            if (poll(&p, 1, 300) == 1 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) == 0 && !err)
                ok = 1;
        }
        close(fd);
    }
    freeaddrinfo(res);
    return ok;
}

static pid_t tool_pid(const Tool *t)
{
    char path[1300];
    snprintf(path, sizeof path, "%s/%s.pid", run_dir(), t->id);
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    long pid = 0;
    if (fscanf(f, "%ld", &pid) != 1)
        pid = 0;
    fclose(f);
    /* we started it as the leader of its own session: a stranger with the number isn't one */
    return pid > 0 && getsid((pid_t) pid) == (pid_t) pid ? (pid_t) pid : 0;
}

/* another machine's helper: its item there, as last asked */
static int remote_item(const Tool *t, RemoteItem *it)
{
    return *t->remote && remote_find(t->remote, t->id, it);
}

int tool_state(const Tool *t)
{
    if (*t->remote) {
        RemoteItem it;
        if (!remote_item(t, &it) || !remote_runs(&it))
            return TOOL_STOPPED;
        return answers(t) ? TOOL_RUNNING : TOOL_STARTING;
    }
    int has_port = *t->address != 0;
    if (kept(t) && tool_pid(t))
        return has_port && !answers(t) ? TOOL_STARTING : TOOL_RUNNING;
    if (has_port)
        return answers(t) ? TOOL_RUNNING : TOOL_STOPPED;
    return kept(t) ? TOOL_STOPPED : TOOL_UNKNOWN;
}

/* ---- running things ---- */
static void expand(const char *in, char *out, size_t n)    /* ~ at the start */
{
    if (in[0] == '~')
        snprintf(out, n, "%s%s", home(), in + 1);
    else
        snprintf(out, n, "%s", in);
}

/* the LoRA folder (AI → Pictures; ~/.config/slynx/ai "loras", ~/loras by default) for the tools'
 * start lines: --lora-model-dir "$SLYNX_LORAS" */
void tools_loras_dir(char *out, size_t n)
{
    const char *v = sx_setting_get("ai", "loras");
    expand(v && *v ? v : "~/loras", out, n);
}

static void loras_env(void)
{
    char p[1024];
    tools_loras_dir(p, sizeof p);
    setenv("SLYNX_LORAS", p, 1);
}

/* a program on its own: forked twice, so it's nobody's child here (no zombie when it ends, and
 * its pid is gone then); child() runs in it. The program's pid back, 0 when it failed. */
static pid_t detached(void (*child)(const void *arg), const void *arg)
{
    int pp[2];
    if (pipe(pp))
        return 0;
    pid_t p = fork();
    if (p == 0) {
        close(pp[0]);
        pid_t g = fork();
        if (g == 0) {
            close(pp[1]);
            setsid();
            child(arg);
            _exit(127);
        }
        if (write(pp[1], &g, sizeof g) != (ssize_t) sizeof g) { /* the parent sees 0 */ }
        _exit(0);
    }
    close(pp[1]);
    pid_t g = 0;
    if (p > 0) {
        if (read(pp[0], &g, sizeof g) != (ssize_t) sizeof g)
            g = 0;
        waitpid(p, NULL, 0);
    }
    close(pp[0]);
    return g > 0 ? g : 0;
}

/* in a terminal window that stays until Enter (sudo and questions are answered there) */
static void run_terminal(const void *arg)
{
    loras_env();
    char cmd[400];                      /* the terminal libslynx picks; its options stay words */
    snprintf(cmd, sizeof cmd, "exec %s -e sh -c \"$1\"", sx_terminal());
    execl("/bin/sh", "sh", "-c", cmd, "sh", (const char *) arg, (char *) NULL);
}

void tool_terminal(const char *script, const char *folder)
{
    char cmd[4096], dir[1024];
    expand(*folder ? folder : "~", dir, sizeof dir);
    char q[1100];
    snprintf(cmd, sizeof cmd, "cd %s && { %s\n}; printf '\\n[finished - press Enter to close] '; read _",
             sx_sh_quote(dir, q, sizeof q), script);
    detached(run_terminal, cmd);
}

/* in the background, its own session; output to the log; 1 started */
static struct { char dir[1024], out[1300]; const char *script; } BG;

static void run_background(const void *arg)
{
    (void) arg;
    loras_env();
    int fd = open(BG.out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int nul = open("/dev/null", O_RDONLY);
    if (fd >= 0) {
        dup2(fd, 1);
        dup2(fd, 2);
    }
    if (nul >= 0)
        dup2(nul, 0);
    if (chdir(BG.dir) != 0)
        _exit(126);
    execl("/bin/sh", "sh", "-c", BG.script, (char *) NULL);
}

/* in the background, its own session; its output to the log (kept) or nowhere; its pid */
static pid_t in_background(const Tool *t, const char *script, int keep)
{
    expand(*t->folder ? t->folder : "~", BG.dir, sizeof BG.dir);
    mkdir(run_dir(), 0755);
    if (keep)
        snprintf(BG.out, sizeof BG.out, "%s/%s.log", run_dir(), t->id);
    else
        snprintf(BG.out, sizeof BG.out, "/dev/null");
    BG.script = script;
    return detached(run_background, NULL);
}

int tool_stop(const Tool *t, char *msg, int len)
{
    if (*t->remote) {
        RemoteItem it;
        if (!remote_item(t, &it)) {
            snprintf(msg, (size_t) len, "%s", _("Nothing runs there."));
            return 1;
        }
        return remote_stop_port(remote_local_port(&it), msg, len);
    }
    if (*t->stop) {
        if (t->terminal)
            tool_terminal(t->stop, t->folder);
        else
            in_background(t, t->stop, 0);
        snprintf(msg, (size_t) len, _("Stopping %s …"), t->title);
        return 1;
    }
    pid_t pid = tool_pid(t);
    if (!pid) {
        snprintf(msg, (size_t) len, _("%s isn't running here."), t->title);
        return 0;
    }
    kill(-pid, SIGTERM);
    for (int i = 0; i < 30 && kill(-pid, 0) == 0; i++)
        usleep(100000);
    if (kill(-pid, 0) == 0)
        kill(-pid, SIGKILL);
    char path[1300];
    snprintf(path, sizeof path, "%s/%s.pid", run_dir(), t->id);
    unlink(path);
    snprintf(msg, (size_t) len, _("%s stopped."), t->title);
    return 1;
}

int tool_start(const Tool *all, int n, const Tool *t, char *msg, int len)
{
    if (*t->remote) {
        RemoteItem it;
        if (!remote_item(t, &it)) {
            snprintf(msg, (size_t) len, _("%s isn't known on %s any more."), t->title, t->remote);
            return 0;
        }
        return remote_start(&it, msg, len);
    }
    if (!*t->start) {
        snprintf(msg, (size_t) len, _("%s has no start command."), t->title);
        return 0;
    }
    /* the ones that can't run together with it go first */
    char list[256];
    snprintf(list, sizeof list, "%s", t->not_with);
    for (char *s = strtok(list, ", "); s; s = strtok(NULL, ", "))
        for (int i = 0; i < n; i++)
            if (!strcmp(all[i].id, s) && strcmp(all[i].id, t->id) && tool_state(&all[i]) >= TOOL_STARTING) {
                char m[200];
                tool_stop(&all[i], m, sizeof m);
            }
    /* never with a model loaded here (one GPU's memory for both): the model goes first, and is
     * gone before it starts. Another machine's model takes nothing here. */
    if (t->not_with_model && tool_state(t) < TOOL_STARTING && llama_running(NULL, 0)) {
        char m[200];
        llama_stop_wait(m, sizeof m);
    }
    if (kept(t)) {
        if (tool_state(t) >= TOOL_STARTING) {
            snprintf(msg, (size_t) len, _("%s is already running."), t->title);
            return 0;
        }
        pid_t p = in_background(t, t->start, 1);
        if (p <= 0) {
            snprintf(msg, (size_t) len, _("Couldn't start %s."), t->title);
            return 0;
        }
        char path[1300];
        snprintf(path, sizeof path, "%s/%s.pid", run_dir(), t->id);
        FILE *f = fopen(path, "w");
        if (f) {
            fprintf(f, "%d\n", (int) p);
            fclose(f);
        }
        snprintf(msg, (size_t) len, _("Starting %s …"), t->title);
        return 1;
    }
    if (t->terminal)
        tool_terminal(t->start, t->folder);
    else
        in_background(t, t->start, 0);
    snprintf(msg, (size_t) len, _("Starting %s …"), t->title);
    return 1;
}

void tools_stop_for_model(void)
{
    static Tool all[TOOL_MAX];
    int n = tools_load(all, TOOL_MAX);
    for (int i = 0; i < n; i++)
        if (all[i].not_with_model && !*all[i].remote && tool_state(&all[i]) >= TOOL_STARTING) {
            char m[200];
            tool_stop(&all[i], m, sizeof m);
        }
}

int tools_stop_all(char *msg, int len)
{
    char done[600] = "", m[300];
    size_t used = 0;
    if (remote_tunnel(LLAMA_PORT, NULL, 0, NULL, 0)) {     /* another machine's model: there, and the tunnel */
        if (remote_stop_port(LLAMA_PORT, m, sizeof m))
            used += (size_t) snprintf(done + used, sizeof done - used, "%s", _("the model"));
    } else if (llama_running(NULL, 0) && llama_stop(m, sizeof m)) {
        used += (size_t) snprintf(done + used, sizeof done - used, "%s", _("the model"));
    }
    static Tool all[TOOL_MAX];
    int n = tools_load(all, TOOL_MAX);
    for (int i = 0; i < n && used < sizeof done - 1; i++)
        if (all[i].stop_all && tool_state(&all[i]) >= TOOL_STARTING && tool_stop(&all[i], m, sizeof m))
            used += (size_t) snprintf(done + used, sizeof done - used, "%s%s", used ? ", " : "", all[i].title);
    if (!*done) {
        snprintf(msg, (size_t) len, "%s", _("Nothing ran."));
        return 0;
    }
    /* TRANSLATORS: %s is a list: "the model, Pictures, Voice configurator" */
    snprintf(msg, (size_t) len, _("Stopped: %s"), done);
    return 1;
}

void tool_button(const Tool *t, int i)
{
    if (i >= 0 && i < t->n_buttons)
        tool_terminal(t->button_cmd[i], t->folder);
}

static void run_open(const void *arg)
{
    execlp("xdg-open", "xdg-open", (const char *) arg, (char *) NULL);
}

void tool_open(const Tool *t)
{
    if (!*t->address)
        return;
    char url[300];
    snprintf(url, sizeof url, "%s%s", strstr(t->address, "://") ? "" : "http://", t->address);
    detached(run_open, url);
}

int tool_log(const Tool *t, char *path, int len)
{
    snprintf(path, (size_t) len, "%s/%s.log", run_dir(), t->id);
    return kept(t) && access(path, R_OK) == 0;
}

/* ---- made and changed in the Tool window ---- */
/* the file's name from the tool's name: "Local example.org" → local-example-org; another one there:
 * -2, -3 … */
static void make_id(const char *name, char *id, size_t n)
{
    size_t k = 0;
    int dash = 0;
    for (const char *c = name; *c && k + 1 < n && k < 60; c++) {
        unsigned char u = (unsigned char) *c;
        if ((u >= 'a' && u <= 'z') || (u >= '0' && u <= '9')) {
            if (dash && k)
                id[k++] = '-';
            id[k++] = (char) u;
            dash = 0;
        } else if (u >= 'A' && u <= 'Z') {
            if (dash && k)
                id[k++] = '-';
            id[k++] = (char) (u - 'A' + 'a');
            dash = 0;
        } else {
            dash = 1;
        }
    }
    id[k] = 0;
    if (!k)
        snprintf(id, n, "tool");
    char base[100], path[1300];
    snprintf(base, sizeof base, "%s", id);
    for (int i = 2; i < 1000; i++) {
        snprintf(path, sizeof path, "%s/%s.txt", tools_dir(), id);
        if (access(path, F_OK) != 0)
            return;
        snprintf(id, n, "%.80s-%d", base, i);
    }
}

/* one line of the file: a value never runs over into the next */
static void put(FILE *f, const char *key, const char *v)
{
    if (!v || !*v)
        return;
    fprintf(f, "%s: ", key);
    for (const char *c = v; *c; c++)
        fputc(*c == '\n' || *c == '\r' ? ' ' : *c, f);
    fputc('\n', f);
}

int tool_save(Tool *t, char *msg, int len)
{
    sx_mkdirs(tools_dir(), 0755);
    if (!*t->id)
        make_id(t->title, t->id, sizeof t->id);
    char path[1300], tmp[1400];
    snprintf(path, sizeof path, "%s/%s.txt", tools_dir(), t->id);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f) {
        snprintf(msg, (size_t) len, _("Couldn't write %s: %s"), tmp, strerror(errno));
        return 0;
    }
    put(f, "name", t->title);
    put(f, "description", t->desc);
    put(f, "group", t->group);
    put(f, "start", t->start);
    put(f, "stop", t->stop);
    put(f, "folder", t->folder);
    put(f, "address", t->address);
    if (t->terminal)
        put(f, "terminal", "yes");
    put(f, "not_with", t->not_with);
    if (t->stop_all)
        put(f, "stop_everything", "yes");
    if (t->not_with_model)
        put(f, "not_with_model", "yes");
    for (int b = 0; b < t->n_buttons; b++)
        if (*t->button_label[b] && *t->button_cmd[b]) {
            char v[600];
            snprintf(v, sizeof v, "%s | %s", t->button_label[b], t->button_cmd[b]);
            put(f, "button", v);
        }
    fputs(t->extra, f);
    int ok = fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok &= fclose(f) == 0;
    if (!ok || rename(tmp, path) != 0) {
        unlink(tmp);
        snprintf(msg, (size_t) len, _("Couldn't write %s: %s"), path, strerror(errno));
        return 0;
    }
    return 1;
}

int tool_delete(const Tool *t)
{
    char path[1300];
    snprintf(path, sizeof path, "%s/%s.txt", tools_dir(), t->id);
    return unlink(path) == 0;
}
