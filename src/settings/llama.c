/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* slynx's language models, its own: nothing here reads or runs another program's files.
 *
 *   ~/.config/slynx/models/<id>.txt   a model's settings, one "key: value" a line:
 *                                         name: Gemma 4 31B
 *                                         description: one line
 *                                         model: gemma-4-31b-Q4_K_M.gguf     (relative: in the models folder)
 *                                         eyes: mmproj-gemma-4.gguf          (an image model's mmproj, optional)
 *                                         gpu_layers: all | auto | a number  (optional; auto: llama-server's choice)
 *                                         options: -c 32768 --jinja          (the rest, as on llama-server's command line)
 *                                         host: …                            (another machine's: listed, not started here)
 *                                     lines it doesn't know stay as they are when it's saved
 *   ~/.config/slynx/ai                models-dir (~/models), llama-server (else the one in PATH), loras
 *   ~/.cache/slynx/llama-server.log   what the running one says
 *   ~/.cache/slynx/llama-used         touched whenever a model is used (llama_used): the idle stop
 *                                     ends a model nobody used for the ai idle-stop minutes (10;
 *                                     "never": it runs until it's stopped)
 *
 * llama-server is started without a shell, its arguments split the way a shell would ("quotes"
 * and 'quotes' and \ escapes), listening on 127.0.0.1:8080 only. "all" GPU layers is sent as 999
 * (a number no model reaches, every version understands it); a model with eyes gets bigger batches
 * (-b/-ub 2048) unless it says otherwise, or pictures don't fit. */
#define _GNU_SOURCE
#include "llama.h"
#include "tools.h"
#include "slynx.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char *home(void)
{
    const char *h = getenv("HOME");
    return h ? h : "";
}

static void expand(const char *in, char *out, size_t n)
{
    if (in[0] == '~')
        snprintf(out, n, "%s%s", home(), in + 1);
    else
        snprintf(out, n, "%s", in);
}

/* a folder with .gguf files in it (or one level down) */
static int has_gguf(const char *dir, int depth)
{
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    int yes = 0;
    struct dirent *e;
    while (!yes && (e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        size_t l = strlen(e->d_name);
        if (l > 5 && !strcasecmp(e->d_name + l - 5, ".gguf")) {
            yes = 1;
        } else if (depth < 1) {
            char p[1200];
            struct stat st;
            snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
            yes = stat(p, &st) == 0 && S_ISDIR(st.st_mode) && has_gguf(p, depth + 1);
        }
    }
    closedir(d);
    return yes;
}

/* nothing set: where the models are, found ("" none) — ~/models, else a "models" folder up to two
 * levels down in your home with .gguf files in it (~/AI-tools/models …) */
int llama_found_models_dir(char *out, size_t n)
{
    char p[1100];
    snprintf(p, sizeof p, "%s/models", home());
    if (has_gguf(p, 0)) {
        snprintf(out, n, "%s", p);
        return 1;
    }
    static const char *const PAT[] = { "%s/*/models", "%s/*/Models", "%s/*/*/models" };
    for (size_t k = 0; k < sizeof PAT / sizeof PAT[0]; k++) {
        char pat[1100];
        snprintf(pat, sizeof pat, PAT[k], home());
        glob_t g;
        int found = 0;
        if (glob(pat, GLOB_ONLYDIR, NULL, &g) == 0)
            for (size_t i = 0; i < g.gl_pathc && !found; i++)
                if (has_gguf(g.gl_pathv[i], 0)) {
                    snprintf(out, n, "%s", g.gl_pathv[i]);
                    found = 1;
                }
        globfree(&g);
        if (found)
            return 1;
    }
    *out = 0;
    return 0;
}

void llama_models_dir(char *out, size_t n)
{
    const char *v = sx_setting_get("ai", "models-dir");
    if (v && *v)
        expand(v, out, n);
    else if (!llama_found_models_dir(out, n))
        expand("~/models", out, n);
}

void llama_server_path(char *out, size_t n)
{
    const char *v = sx_setting_get("ai", "llama-server");
    *out = 0;
    if (v && *v) {
        char p[1024];
        expand(v, p, sizeof p);
        if (access(p, X_OK) == 0)
            snprintf(out, n, "%s", p);
        return;
    }
    if (!sx_which("llama-server", out, n))
        llama_found_server(out, n);
}

/* nothing set and not in PATH: llama-server where llama.cpp usually ends up, built or unpacked
 * (~/llama.cpp, ~/src/llama.cpp, ~/AI-tools/llama.cpp, /opt/llama.cpp …); "" none */
int llama_found_server(char *out, size_t n)
{
    static const char *const PAT[] = {
        "%s/llama.cpp*/build/bin/llama-server", "%s/*/llama.cpp*/build/bin/llama-server",
        "%s/llama*/llama-server", "%s/*/llama*/llama-server", "%s/llama.cpp*/bin/llama-server",
        "%s/*/llama.cpp*/bin/llama-server", "%s/.local/bin/llama-server",
        "/opt/llama.cpp*/build/bin/llama-server", "/opt/llama*/llama-server", "/opt/llama.cpp*/bin/llama-server",
    };
    for (size_t k = 0; k < sizeof PAT / sizeof PAT[0]; k++) {
        char pat[1100];
        snprintf(pat, sizeof pat, PAT[k], home());
        glob_t g;
        int found = 0;
        if (glob(pat, 0, NULL, &g) == 0)
            for (size_t i = 0; i < g.gl_pathc && !found; i++)
                if (access(g.gl_pathv[i], X_OK) == 0) {
                    snprintf(out, n, "%s", g.gl_pathv[i]);
                    found = 1;
                }
        globfree(&g);
        if (found)
            return 1;
    }
    *out = 0;
    return 0;
}

void llama_launchers_dir(char *out, size_t n)
{
    sx_config_path("slynx/models", out, n);
}

void llama_launcher_path(const char *id, char *out, size_t n)
{
    char d[1024];
    llama_launchers_dir(d, sizeof d);
    snprintf(out, n, "%s/%.90s.txt", d, id);
}

void llama_file(const char *f, char *out, size_t n)
{
    if (f[0] == '/' || f[0] == '~') {
        expand(f, out, n);
    } else {
        char d[1024];
        llama_models_dir(d, sizeof d);
        snprintf(out, n, "%.600s/%.400s", d, f);
    }
}

static int by_name(const void *a, const void *b)
{
    const Launcher *x = a, *y = b;
    if (!!*x->host != !!*y->host)
        return *x->host ? 1 : -1;       /* this machine's first */
    return strcasecmp(x->name, y->name);
}

int llama_launchers_load(Launcher *l, int max)
{
    char d[1024], pat[1100];
    llama_launchers_dir(d, sizeof d);
    snprintf(pat, sizeof pat, "%s/*.txt", d);
    glob_t g;
    if (glob(pat, 0, NULL, &g) != 0)
        return 0;
    int n = 0;
    for (size_t i = 0; i < g.gl_pathc && n < max; i++) {
        FILE *f = fopen(g.gl_pathv[i], "re");
        if (!f)
            continue;
        Launcher *x = &l[n];
        memset(x, 0, sizeof *x);
        const char *b = strrchr(g.gl_pathv[i], '/') + 1;
        snprintf(x->id, sizeof x->id, "%.*s", (int) (strlen(b) - 4), b);
        char line[1400], k[32], v[1300];
        while (fgets(line, sizeof line, f)) {
            if (sscanf(line, "%31[a-z_]: %1299[^\n]", k, v) != 2)
                continue;
            if (!strcmp(k, "name"))
                snprintf(x->name, sizeof x->name, "%.127s", v);
            else if (!strcmp(k, "description"))
                snprintf(x->desc, sizeof x->desc, "%.299s", v);
            else if (!strcmp(k, "model"))
                snprintf(x->model, sizeof x->model, "%.299s", v);
            else if (!strcmp(k, "eyes"))
                snprintf(x->eyes, sizeof x->eyes, "%.299s", v);
            else if (!strcmp(k, "host"))
                snprintf(x->host, sizeof x->host, "%.63s", v);
            else if (!strcmp(k, "gpu_layers"))
                snprintf(x->layers, sizeof x->layers, "%.31s", v);
            else if (!strcmp(k, "options"))
                snprintf(x->options, sizeof x->options, "%.1199s", v);
        }
        fclose(f);
        if (!*x->name)
            memcpy(x->name, x->id, strlen(x->id) + 1);     /* id (96) fits name (128) */
        if (*x->model) {
            char full[1100];
            llama_file(x->model, full, sizeof full);
            x->present = access(full, R_OK) == 0;
        }
        n++;
    }
    globfree(&g);
    qsort(l, (size_t) n, sizeof *l, by_name);
    return n;
}

pid_t llama_running(char *model, size_t n)
{
    if (model && n)
        *model = 0;
    DIR *d = opendir("/proc");
    if (!d)
        return 0;
    pid_t found = 0;
    struct dirent *e;
    while (!found && (e = readdir(d))) {
        if (!isdigit((unsigned char) e->d_name[0]))
            continue;
        char p[300], comm[32] = "";
        snprintf(p, sizeof p, "/proc/%s/comm", e->d_name);
        FILE *f = fopen(p, "re");
        if (!f)
            continue;
        if (fgets(comm, sizeof comm, f))
            comm[strcspn(comm, "\n")] = 0;
        fclose(f);
        struct stat st;
        snprintf(p, sizeof p, "/proc/%s", e->d_name);
        if (strcmp(comm, "llama-server") || stat(p, &st) != 0 || st.st_uid != getuid())
            continue;                   /* yours only */
        char state = 0;                 /* a dead one nobody has reaped yet (Z) doesn't run */
        snprintf(p, sizeof p, "/proc/%s/stat", e->d_name);
        f = fopen(p, "re");
        if (f) {
            char sb[512];
            size_t sn = fread(sb, 1, sizeof sb - 1, f);
            sb[sn] = 0;
            fclose(f);
            char *close = strrchr(sb, ')');
            if (close && close[1] == ' ')
                state = close[2];
        }
        if (state == 'Z' || state == 'X')
            continue;
        snprintf(p, sizeof p, "/proc/%s/cmdline", e->d_name);
        f = fopen(p, "re");
        if (!f)
            continue;
        char buf[8192];
        size_t got = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[got] = 0;
        for (size_t i = 0; i < got;) {
            const char *arg = buf + i;
            size_t al = strlen(arg);
            if ((!strcmp(arg, "-m") || !strcmp(arg, "--model")) && i + al + 1 < got && model)
                snprintf(model, n, "%s", arg + al + 1);
            i += al + 1;
        }
        found = (pid_t) atoi(e->d_name);
    }
    closedir(d);
    return found;
}

/* ---- the command line ---- */
typedef struct {
    char *v[160];
    int n;
    char store[6000];
    size_t used;
} Argv;

static int add(Argv *a, const char *s)
{
    size_t l = strlen(s) + 1;
    if (a->n >= 158 || a->used + l > sizeof a->store)
        return 0;
    memcpy(a->store + a->used, s, l);
    a->v[a->n++] = a->store + a->used;
    a->used += l;
    a->v[a->n] = NULL;
    return 1;
}

/* "options:" into words, the way sh splits them (no variables, no globbing: words only); 0 when a
 * quote never ends */
static int split(Argv *a, const char *s)
{
    char w[1300];
    while (*s) {
        while (*s == ' ' || *s == '\t')
            s++;
        if (!*s)
            break;
        size_t k = 0;
        while (*s && *s != ' ' && *s != '\t' && k < sizeof w - 1) {
            if (*s == '\'' || *s == '"') {
                char q = *s++;
                while (*s && *s != q && k < sizeof w - 1) {
                    if (q == '"' && *s == '\\' && (s[1] == '"' || s[1] == '\\'))
                        s++;
                    w[k++] = *s++;
                }
                if (*s != q)
                    return 0;
                s++;
            } else if (*s == '\\' && s[1]) {
                w[k++] = s[1];
                s += 2;
            } else {
                w[k++] = *s++;
            }
        }
        w[k] = 0;
        if (!add(a, w))
            return 0;
    }
    return 1;
}

static int has(const Argv *a, const char *x, const char *y, const char *z)
{
    for (int i = 0; i < a->n; i++)
        if (!strcmp(a->v[i], x) || (y && !strcmp(a->v[i], y)) || (z && !strcmp(a->v[i], z)))
            return 1;
    return 0;
}

/* ---- the idle stop ---- */
int llama_idle_watch = 1;
static void cache_file(const char *name, char *out, size_t n)
{
    const char *c = getenv("XDG_CACHE_HOME");
    if (c && *c == '/')
        snprintf(out, n, "%s/aicove/%s", c, name);
    else
        snprintf(out, n, "%s/.cache/aicove/%s", home(), name);
}

void llama_used(void)
{
    char path[1100];
    cache_file("llama-used", path, sizeof path);
    sx_mkdirs_for(path, 0755);
    int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    if (fd >= 0) {
        futimens(fd, NULL);         /* now */
        close(fd);
    }
}

int llama_idle_minutes(void)
{
    const char *v = sx_setting_get("ai", "idle-stop");
    if (v && !strcasecmp(v, "never"))
        return 0;
    int m = v && *v ? atoi(v) : 10;
    return m > 0 ? m : 10;
}

/* a process of its own beside the model: every 30 s, has nobody used it for the idle minutes? Then
 * it's stopped. It ends with the model it was started for (another start has its own). */
static void watch_idle(void)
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
    pid_t model = 0;
    for (int i = 0; i < 40 && !model; i++) {    /* the model it watches: the one just started */
        sleep(1);
        model = llama_running(NULL, 0);
    }
    char stamp[1100];
    cache_file("llama-used", stamp, sizeof stamp);
    while (model) {
        sleep(30);
        char p_[64];
        snprintf(p_, sizeof p_, "/proc/%d", (int) model);
        if (access(p_, F_OK) != 0 || llama_running(NULL, 0) != model)
            break;                  /* stopped, or another one runs (with its own watcher) */
        int m = llama_idle_minutes();
        struct stat st;
        if (m <= 0 || stat(stamp, &st) != 0)
            continue;
        if (time(NULL) - st.st_mtime >= (time_t) m * 60) {
            kill(model, SIGTERM);
            break;
        }
    }
    _exit(0);
}

/* on its own: its own session, nobody's child here, its output into the log */
static int launch(Argv *a, char *msg, int len)
{
    char dir[1024], log[1100];
    const char *c = getenv("XDG_CACHE_HOME");
    if (c && *c == '/')
        snprintf(dir, sizeof dir, "%s/aicove", c);
    else
        snprintf(dir, sizeof dir, "%s/.cache/aicove", home());
    sx_mkdirs(dir, 0755);
    snprintf(log, sizeof log, "%s/llama-server.log", dir);
    pid_t p = fork();
    if (p < 0) {
        snprintf(msg, (size_t) len, "%s", _("Couldn't start llama-server."));
        return 0;
    }
    if (p == 0) {
        if (fork() != 0)
            _exit(0);
        setsid();
        int in = open("/dev/null", O_RDONLY), out = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (in >= 0)
            dup2(in, 0);
        if (out >= 0) {
            dup2(out, 1);
            dup2(out, 2);
        }
        sx_close_from(3);
        if (chdir(home()) != 0) {
            /* stays where it is */
        }
        execv(a->v[0], a->v);
        _exit(127);
    }
    while (waitpid(p, NULL, 0) < 0 && errno == EINTR)
        ;
    llama_used();                   /* just started: it counts as used */
    if (llama_idle_watch)           /* (started for another machine: that one stops it) */
        watch_idle();
    snprintf(msg, (size_t) len, _("Starting … (a big model takes a moment; its log: %s)"), log);
    return 1;
}

static int base(Argv *a, const char *model, char *msg, int len)
{
    char server[1024], port[16];
    llama_server_path(server, sizeof server);
    if (!*server) {
        snprintf(msg, (size_t) len, "%s", _("llama-server isn't there: set where it is under AI → Models."));
        return 0;
    }
    if (access(model, R_OK) != 0) {
        snprintf(msg, (size_t) len, _("Its model file is missing: %.300s"), model);
        return 0;
    }
    if (llama_running(NULL, 0)) {
        snprintf(msg, (size_t) len, "%s", _("A model runs already: stop it first."));
        return 0;
    }
    snprintf(port, sizeof port, "%d", LLAMA_PORT);
    a->n = 0;
    a->used = 0;
    return add(a, server) && add(a, "-m") && add(a, model) && add(a, "--host") && add(a, "127.0.0.1") &&
           add(a, "--port") && add(a, port);
}

int llama_start(const Launcher *l, char *msg, int len)
{
    if (*l->host) {
        snprintf(msg, (size_t) len, _("%s runs on %s: it isn't started from here."), l->name, l->host);
        return 0;
    }
    if (!*l->model) {
        snprintf(msg, (size_t) len, _("%s has no model file: Settings."), l->name);
        return 0;
    }
    char model[1100];
    llama_file(l->model, model, sizeof model);
    static Argv a;
    if (!base(&a, model, msg, len))
        return 0;
    if (*l->layers && strcmp(l->layers, "auto")) {
        if (strcmp(l->layers, "all") && strspn(l->layers, "0123456789") != strlen(l->layers)) {
            snprintf(msg, (size_t) len, _("%s: GPU layers must be all, auto or a number."), l->name);
            return 0;
        }
        add(&a, "-ngl");
        add(&a, strcmp(l->layers, "all") ? l->layers : "999");
    }
    if (*l->eyes) {
        char eyes[1100];
        llama_file(l->eyes, eyes, sizeof eyes);
        add(&a, "--mmproj");
        add(&a, eyes);
    }
    int at = a.n;
    if (!split(&a, l->options)) {
        snprintf(msg, (size_t) len, _("%s: its options line has a quote that never ends."), l->name);
        return 0;
    }
    if (*l->eyes) {                     /* pictures need room in one batch */
        Argv opts = { .n = 0 };
        for (int i = at; i < a.n; i++)
            add(&opts, a.v[i]);
        if (!has(&opts, "-b", "--batch-size", NULL)) {
            add(&a, "-b");
            add(&a, "2048");
        }
        if (!has(&opts, "-ub", "--ubatch-size", NULL)) {
            add(&a, "-ub");
            add(&a, "2048");
        }
    }
    tools_stop_for_model();             /* the helpers that never share the GPU with a model go first */
    return launch(&a, msg, len);
}

int llama_start_file(const char *path, char *msg, int len)
{
    static Argv a;
    if (!base(&a, path, msg, len))
        return 0;
    add(&a, "-ngl");
    add(&a, "999");
    tools_stop_for_model();
    return launch(&a, msg, len);
}

int llama_stop(char *msg, int len)
{
    pid_t p = llama_running(NULL, 0);
    if (!p) {
        snprintf(msg, (size_t) len, "%s", _("No model runs."));
        return 1;
    }
    if (kill(p, SIGTERM) != 0) {
        snprintf(msg, (size_t) len, _("Couldn't stop it: %s"), strerror(errno));
        return 0;
    }
    snprintf(msg, (size_t) len, "%s", _("Stopped."));
    return 1;
}

int llama_stop_wait(char *msg, int len)
{
    if (!llama_stop(msg, len))
        return 0;
    for (int i = 0; i < 100 && llama_running(NULL, 0); i++)     /* 10 s: its memory free again */
        usleep(100000);
    if (llama_running(NULL, 0)) {
        snprintf(msg, (size_t) len, "%s", _("The running model doesn't stop."));
        return 0;
    }
    return 1;
}
