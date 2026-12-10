/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A persona's machines: the ones its "machines:" names (persona window → Machines). "here" is this
 * one; the others are Hosts in ~/.ssh/config, checked against that list at every call, so a model
 * can never name another one. Its tools:
 *
 *   machine_info       name, system, kernel, uptime, memory, disks
 *   machine_packages   installed packages, by part of their name (Slackware, Debian, Arch, RPM)
 *   machine_ports      what listens (ss, else netstat)
 *   machine_processes  what runs, busiest first (program names only: command lines can hold passwords)
 *   machine_read       a text file (from the top, or its end: logs) or a folder's list; the never-list
 *                      (files_never_anywhere) is checked on the path and on where its links lead
 *   machine_run        a command, as you: only for a persona allowed to (machine-commands: ask; else
 *                      it isn't offered and is refused), only after your yes, the exact command shown,
 *                      and anything in it that's on the never-list said
 *
 * Looking runs by itself: fixed little sh scripts, what the model gives (a name, a path) goes in as
 * their arguments, never into the script. Other machines are reached with AIcove's own key for this only
 * (~/.ssh/aicove_machines_ed25519, not the tunnels' aicove_<host>): ssh -G says the address, user and port your config gives that Host, then
 * ssh runs with an empty config (-F /dev/null), so none of your keys (nor your agent's) is ever
 * offered, and a host key it doesn't know fails (BatchMode) instead of being taken. No key yet:
 * the other machines say so. Root: never; no password is ever asked or given: sudo runs as sudo -n
 * (fine where none is needed, else it fails at once), su refuses, and the model gives you the command.
 *
 * Ending it (Stop, or too long): here everything it started is one process group, ended at once.
 * On another machine ssh gets a terminal (-tt): when ssh is ended, the far side hangs up and what
 * runs there gets SIGHUP (no terminal: it would run on there to its end). Pagers are switched off and
 * colours dropped (TERM=dumb, PAGER=cat …, escape sequences taken out of what comes back). Jobs
 * (no Stop) run under timeout instead of the timer.
 *
 * Every call goes into ~/.local/state/aicove/machines.log (machine, what, the command or path; never
 * what came back). */
#define _GNU_SOURCE
#include "machines.h"
#include "files.h"
#include "../settings/remote.h"
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define LOOK_SECS "40"              /* a look at most; then it's ended */
#define RUN_SECS "600"              /* a command at most */
#define MAX_OUTPUT 24000            /* characters handed back to the model in one answer */
#define MAX_COMMAND 4000
#define MAX_PATH_ARG 2000
#define KEY_FILE ".ssh/aicove_machines_ed25519"
#define MAX_HOSTS 64

enum { T_INFO, T_PACKAGES, T_PORTS, T_PROCESSES, T_READ, T_RUN, N_TOOLS };
static const char *const NAMES[N_TOOLS] = { "machine_info", "machine_packages", "machine_ports",
                                            "machine_processes", "machine_read", "machine_run" };

/* ---- the scripts (sh, on the machine; $1 … what the model gave) ---- */
/* before every one: no pagers or colours (a terminal on other machines), no passwords */
static const char PRELUDE[] =
    "export TERM=dumb PAGER=cat SYSTEMD_PAGER=cat GIT_PAGER=cat MANPAGER=cat NO_COLOR=1 SYSTEMD_COLORS=0\n"
    "sudo() { command sudo -n \"$@\"; }\n"
    "su() { echo 'su asks for a password: give the user the command instead.' >&2; return 1; }\n";
static const char INFO_SH[] =
    "h=$(hostname 2>/dev/null || cat /etc/hostname 2>/dev/null); echo \"name: $h\"\n"
    "uname -srmo 2>/dev/null\n"
    "[ -r /etc/slackware-version ] && cat /etc/slackware-version\n"
    "[ -r /etc/os-release ] && sed -n 's/^PRETTY_NAME=//p' /etc/os-release\n"
    "echo; uptime\n"
    "echo; free -h 2>/dev/null\n"
    "echo; df -hT -x tmpfs -x devtmpfs -x squashfs -x overlay 2>/dev/null || df -h\n"
    "exit 0\n";
static const char PACKAGES_SH[] =
    "list() {\n"
    "  if [ -d /var/log/packages ]; then ls /var/log/packages\n"
    "  elif command -v dpkg-query >/dev/null 2>&1; then dpkg-query -W -f '${Package} ${Version}\\n'\n"
    "  elif command -v pacman >/dev/null 2>&1; then pacman -Q\n"
    "  elif command -v rpm >/dev/null 2>&1; then rpm -qa | sort\n"
    "  else return 3; fi\n"
    "}\n"
    "all=$(list) || { echo 'No package list known on this machine.'; exit 0; }\n"
    "hits=$(printf '%s\\n' \"$all\" | grep -i -F -e \"$1\")\n"
    "if [ -z \"$hits\" ]; then echo 'None matches.'; exit 0; fi\n"
    "n=$(printf '%s\\n' \"$hits\" | wc -l); echo \"$n installed:\"\n"
    "printf '%s\\n' \"$hits\" | head -n 400\n";
static const char PORTS_SH[] =
    "{ ss -tulpn 2>/dev/null || netstat -tulpn 2>/dev/null || echo 'Neither ss nor netstat here.'; } | head -n 200\n";
static const char PROCESSES_SH[] =
    "ps -eo pid,user,pcpu,pmem,etime,comm --sort=-pcpu 2>/dev/null | head -n 60 || ps -e | head -n 60\n";
static const char WHERE_SH[] =       /* where a path leads (links followed), ~ as that machine's home */
    "p=$1\n"
    "case $p in '~') p=$HOME ;; '~/'*) p=$HOME/${p#'~/'} ;; esac\n"
    "readlink -f -- \"$p\" 2>/dev/null || realpath -- \"$p\" 2>/dev/null || printf '%s\\n' \"$p\"\n";
static const char READ_SH[] =
    "p=$1; n=$2\n"
    "if [ -d \"$p\" ]; then ls -la -- \"$p\" | head -n 500; exit 0; fi\n"
    "if [ ! -e \"$p\" ]; then echo \"Not there: $p\"; exit 0; fi\n"
    "if [ ! -r \"$p\" ]; then echo \"No permission to read $p (root only?).\"; exit 0; fi\n"
    "if [ -f \"$p\" ] && [ -s \"$p\" ] && ! head -c 8000 -- \"$p\" | grep -qI . ; then echo \"$p is not a text file.\"; exit 0; fi\n"
    "t=$(wc -l < \"$p\" 2>/dev/null); echo \"$p ($t lines; $3 $n):\"\n"
    "if [ \"$3\" = last ]; then tail -n \"$n\" -- \"$p\"; else head -n \"$n\" -- \"$p\"; fi | cut -c1-1000\n";

/* ---- text ---- */
static char *fmt(const char *f, ...) __attribute__((format(printf, 1, 2)));
static char *fmt(const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    char *s = NULL;
    if (vasprintf(&s, f, ap) < 0)
        s = NULL;
    va_end(ap);
    return s ? s : strdup("");
}

/* what came back, fit for the model: broken UTF-8 and control characters out (but lines and tabs) */
static char *clean(const char *s)
{
    size_t n = strlen(s), k = 0;
    char *o = malloc(n + 1);
    if (!o)
        return strdup("");
    for (size_t i = 0; i < n;) {
        unsigned char c = (unsigned char) s[i];
        int len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        int ok = len > 0 && i + (size_t) len <= n;
        for (int j = 1; ok && j < len; j++)
            ok = ((unsigned char) s[i + (size_t) j] & 0xC0) == 0x80;
        if (ok && len == 2)
            ok = c >= 0xC2;
        if (!ok) {
            o[k++] = '?';
            i++;
            continue;
        }
        if (c == 0x1b) {            /* an escape sequence (colours, the cursor): left out whole */
            i++;
            if (i < n && s[i] == '[') {
                for (i++; i < n && !((unsigned char) s[i] >= 0x40 && (unsigned char) s[i] <= 0x7e); i++)
                    ;
                i += i < n;
            } else if (i < n && s[i] == ']') {
                for (i++; i < n && s[i] != 0x07 && s[i] != 0x1b; i++)
                    ;
                i += i < n && s[i] == 0x07;
            } else if (i < n) {
                i++;
            }
            continue;
        }
        if (len == 1 && c < 0x20 && c != '\n' && c != '\t') {
            i++;
            continue;
        }
        memcpy(o + k, s + i, (size_t) len);
        k += (size_t) len;
        i += (size_t) len;
    }
    o[k] = 0;
    return o;
}

static size_t char_start(const char *s, size_t at)  /* back to the start of the character at */
{
    while (at > 0 && ((unsigned char) s[at] & 0xC0) == 0x80)
        at--;
    return at;
}

/* too long: its start and its end, with how much was left out between (malloc'd, frees s) */
static char *cut(char *s)
{
    size_t n = strlen(s);
    if (n <= MAX_OUTPUT)
        return s;
    size_t head = char_start(s, 4000), tail = char_start(s, n - (MAX_OUTPUT - 4000));
    char *o = fmt("%.*s\n… (%zu characters left out) …\n%s", (int) head, s, tail - head, s + tail);
    free(s);
    return o;
}

/* ---- which machines ---- */
static int in_ssh_config(const char *m)
{
    static SshHost h[MAX_HOSTS];
    int n = remote_ssh_hosts(h, MAX_HOSTS);
    for (int i = 0; i < n; i++)
        if (!strcmp(h[i].name, m))
            return 1;
    return 0;
}

/* the ones it may use now: listed, and here or in ~/.ssh/config; how many */
static int usable(const char *machines, char (*out)[64], int max)
{
    char list[600];
    int n = 0;
    snprintf(list, sizeof list, "%s", machines ? machines : "");
    for (char *save = NULL, *one = strtok_r(list, ",", &save); one && n < max; one = strtok_r(NULL, ",", &save)) {
        sx_trim(one);
        if (*one && *one != '-' && strlen(one) < 64 && (!strcmp(one, "here") || in_ssh_config(one)))
            snprintf(out[n++], 64, "%s", one);
    }
    return n;
}

static void key_path(char *out, size_t n)
{
    const char *home = getenv("HOME");
    snprintf(out, n, "%s/%s", home && *home ? home : "", KEY_FILE);
}

typedef struct {
    int here;
    char name[64];                  /* as the persona says it */
    char address[256], user[64], port[16];
} Target;

/* the machine the model named, if it may: 0 and *why (malloc'd) if not */
static int target_for(const Persona *p, const char *m, Target *t, char **why)
{
    memset(t, 0, sizeof *t);
    char have[16][64], all[16 * 66] = "";
    int n = usable(p->machines, have, 16);
    for (int i = 0; i < n; i++)
        snprintf(all + strlen(all), sizeof all - strlen(all), "%s%s", i ? ", " : "", have[i]);
    if (!m || !*m) {
        *why = fmt("Say which machine: %s.", all);
        return 0;
    }
    int ok = 0;
    for (int i = 0; i < n && !ok; i++)
        ok = !strcmp(have[i], m);
    if (!ok) {
        *why = fmt("Not allowed: %s is not one of your machines (%s). Don't look for another way; tell the user.", m,
                   n ? all : "none");
        return 0;
    }
    snprintf(t->name, sizeof t->name, "%s", m);
    if (!strcmp(m, "here")) {
        t->here = 1;
        return 1;
    }
    char key[1100];
    key_path(key, sizeof key);
    if (access(key, R_OK) != 0) {
        *why = fmt("AIcove has no key of its own for this yet (~/%s), so it can't reach %s. Tell the user.", KEY_FILE, m);
        return 0;
    }
    char *argv[] = { "ssh", "-G", "--", (char *) m, NULL }, *out = NULL;
    int code = sx_run(argv, NULL, NULL, SX_RUN_QUIET, &out);
    char line[600];
    for (const char *at = out; code == 0 && at && sx_next_line(&at, line, sizeof line);) {
        char *v = strchr(line, ' ');
        if (!v)
            continue;
        *v++ = 0;
        if (!strcmp(line, "hostname"))
            snprintf(t->address, sizeof t->address, "%s", v);
        else if (!strcmp(line, "user"))
            snprintf(t->user, sizeof t->user, "%s", v);
        else if (!strcmp(line, "port"))
            snprintf(t->port, sizeof t->port, "%s", v);
    }
    sx_run_free(out);
    if (!*t->address || !*t->user || !*t->port) {
        *why = fmt("Can't read the ssh settings for %s.", m);
        return 0;
    }
    return 1;
}

/* ---- the program for one step ---- */
typedef struct {
    char *v[48];
    int n, bad;
    char buf[48000];
    size_t used;
} Argv;

static void arg(Argv *a, const char *s)
{
    size_t l = strlen(s) + 1;
    if (a->n >= 47 || a->used + l > sizeof a->buf) {
        a->bad = 1;
        return;
    }
    memcpy(a->buf + a->used, s, l);
    a->v[a->n++] = a->buf + a->used;
    a->v[a->n] = NULL;
    a->used += l;
}

static void argf(Argv *a, const char *f, const char *v)
{
    char s[1400];
    snprintf(s, sizeof s, f, v);
    arg(a, s);
}

/* sh -c PRELUDE+script on the machine, args as its $1 …; secs: under timeout (jobs), NULL: the
 * caller ends it (the chat's timer, Stop) */
static int build(Argv *a, const Target *t, const char *script, const char *const *args, int n, const char *secs)
{
    memset(a, 0, sizeof *a);
    char *full = NULL;
    if (asprintf(&full, "%s%s", PRELUDE, script) < 0)
        return 0;
    if (secs) {
        arg(a, "timeout");
        arg(a, "-k");
        arg(a, "5");
        arg(a, secs);
    }
    if (t->here) {
        arg(a, "sh");
        arg(a, "-c");
        arg(a, full);
        arg(a, "sh");
        for (int i = 0; i < n; i++)
            arg(a, args[i]);
        free(full);
        return !a->bad;
    }
    char key[1100];
    key_path(key, sizeof key);
    static const char *const OPTS[] = { "BatchMode=yes", "ConnectTimeout=8", "ServerAliveInterval=15",
                                        "ServerAliveCountMax=4", "LogLevel=ERROR", "IdentitiesOnly=yes",
                                        "IdentityAgent=none", NULL };
    arg(a, "ssh");
    arg(a, "-F");
    arg(a, "/dev/null");
    arg(a, "-tt");                  /* a terminal there: ended here, it hangs up there too */
    for (int i = 0; OPTS[i]; i++) {
        arg(a, "-o");
        arg(a, OPTS[i]);
    }
    arg(a, "-o");
    argf(a, "IdentityFile=%s", key);
    arg(a, "-o");
    argf(a, "User=%s", t->user);
    arg(a, "-o");
    argf(a, "Port=%s", t->port);
    arg(a, "--");
    arg(a, t->address);
    static char remote[44000], q[(MAX_COMMAND + sizeof PRELUDE) * 4 + 8];
    snprintf(remote, sizeof remote, "sh -c %s sh", sx_sh_quote(full, q, sizeof q));
    free(full);
    for (int i = 0; i < n; i++) {
        size_t l = strlen(remote);
        if (l + 4 * strlen(args[i]) + 8 >= sizeof remote) {
            a->bad = 1;
            break;
        }
        snprintf(remote + l, sizeof remote - l, " %s", sx_sh_quote(args[i], q, sizeof q));
    }
    arg(a, remote);
    return !a->bad;
}

/* ---- the log ---- */
static void log_call(const char *persona, const char *machine, const char *what, const char *outcome,
                     const char *detail)
{
    const char *st = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
    char dir[1100], file[1200], when[32];
    if (st && *st)
        snprintf(dir, sizeof dir, "%s/aicove", st);
    else
        snprintf(dir, sizeof dir, "%s/.local/state/aicove", home ? home : "");
    sx_mkdirs(dir, 0700);
    snprintf(file, sizeof file, "%s/machines.log", dir);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &tm);
    char one[1000];                 /* a command on one line */
    snprintf(one, sizeof one, "%s", detail ? detail : "");
    for (char *c = one; *c; c++)
        if (*c == '\n' || *c == '\r' || *c == '\t')
            *c = ' ';
    FILE *f = fopen(file, "ae");
    if (f) {
        fprintf(f, "%s  %-20.20s  %-10.10s  %-17s  %-11s  %s\n", when, persona, machine, what, outcome, one);
        fclose(f);
    }
}

/* ---- one call ---- */
typedef struct {
    SxApp *app;
    MachinesDone done;
    void *data;
    Target t;
    char persona[128];
    int kind, step;                 /* machine_read: 0 where the path leads, 1 reading it */
    char arg[MAX_PATH_ARG + 1];     /* the name (packages) or path (read) */
    char lines[16];
    int last;                       /* read its end (logs) */
    char *command;                  /* machine_run */
    pid_t pid;                      /* running now (its group) */
    int timer, timed_out;           /* the chat's: ended when it takes too long */
} Call;

struct MachinesRun {
    Call c;
};

static pid_t RUNNING;
static int STOPPED;

static void call_free(Call *c)
{
    free(c->command);
    free(c);
}

static int kind_of(const char *name)
{
    for (int i = 0; name && i < N_TOOLS; i++)
        if (!strcmp(name, NAMES[i]))
            return i;
    return -1;
}

/* the arguments into c; 0 and *why (malloc'd) when they won't do */
static int prepare(const Persona *p, const char *name, const char *arguments, Call *c, char **why)
{
    memset(c, 0, sizeof *c);
    c->kind = kind_of(name);
    snprintf(c->persona, sizeof c->persona, "%s", p->name);
    SxJson *a = sx_json_parse(arguments && *arguments ? arguments : "{}", (size_t) -1, NULL);
    if (!a) {
        *why = strdup("The arguments aren't JSON.");
        return 0;
    }
    int ok = c->kind >= 0 && target_for(p, sx_json_str(sx_json_get(a, "machine")), &c->t, why);
    if (c->kind < 0 && ok == 0)
        *why = fmt("No such tool: %s.", name ? name : "");
    if (ok && c->kind == T_PACKAGES) {
        const char *n = sx_json_str_or(sx_json_get(a, "name"), "");
        snprintf(c->arg, sizeof c->arg, "%.200s", n);
    } else if (ok && c->kind == T_READ) {
        const char *path = sx_json_str_or(sx_json_get(a, "path"), "");
        long n = (long) sx_json_int(sx_json_get(a, "lines"), 300);
        if (!*path || strlen(path) > MAX_PATH_ARG) {
            *why = strdup(*path ? "That path is too long." : "Say which path.");
            ok = 0;
        } else {
            const char *never = files_never_anywhere(path);
            if (never) {
                *why = fmt("Not allowed: %s can never be read, %s. Don't look for another way; tell the user.", path,
                           never);
                log_call(c->persona, c->t.name, NAMES[c->kind], "refused", path);
                ok = 0;
            }
        }
        snprintf(c->arg, sizeof c->arg, "%s", path);
        snprintf(c->lines, sizeof c->lines, "%ld", n < 1 ? 1 : n > 2000 ? 2000 : n);
        c->last = sx_json_bool(sx_json_get(a, "from_end"), 0);
    } else if (ok && c->kind == T_RUN) {
        const char *cmd = sx_json_str_or(sx_json_get(a, "command"), "");
        char *copy = strdup(cmd);
        if (copy)
            sx_trim(copy);
        if (!copy || !*copy || strlen(copy) > MAX_COMMAND) {
            *why = strdup(copy && *copy ? "That command is too long." : "Say which command.");
            free(copy);
            ok = 0;
        } else {
            c->command = copy;
        }
    }
    sx_json_free(a);
    return ok;
}

/* the program for c's step now (wait: under timeout, nobody to Stop it), and how long it may take;
 * 0 it can't be made */
static int step_argv(Call *c, Argv *a, int wait, int *seconds)
{
    const char *args[3], *script = NULL;
    int n = 0;
    const char *secs = LOOK_SECS;
    switch (c->kind) {
    case T_INFO:
        script = INFO_SH;
        break;
    case T_PACKAGES:
        script = PACKAGES_SH;
        args[n++] = c->arg;
        break;
    case T_PORTS:
        script = PORTS_SH;
        break;
    case T_PROCESSES:
        script = PROCESSES_SH;
        break;
    case T_READ:
        script = c->step ? READ_SH : WHERE_SH;
        args[n++] = c->arg;
        if (c->step) {
            args[n++] = c->lines;
            args[n++] = c->last ? "last" : "first";
        }
        break;
    default:
        script = c->command;
        secs = RUN_SECS;
        break;
    }
    *seconds = atoi(secs);
    return build(a, &c->t, script, args, n, wait ? secs : NULL);
}

static const char *shown(const Target *t)   /* the machine, as the model and you read it */
{
    return t->here ? "this computer" : t->name;
}

/* what a step gave: the answer (malloc'd), or NULL and the next step ready in c */
static char *after(Call *c, int code, const char *out)
{
    const char *what = NAMES[c->kind];
    const char *detail = c->kind == T_RUN ? c->command : c->arg;
    if (STOPPED) {
        log_call(c->persona, c->t.name, what, "stopped", detail);
        return strdup("Stopped by the user.");
    }
    if (!c->t.here && code == 255) {
        char *said = clean(out ? out : "");
        sx_trim(said);
        log_call(c->persona, c->t.name, what, "unreachable", detail);
        char *r = fmt("Couldn't reach %s: %.500s", c->t.name, *said ? said : "ssh failed");
        free(said);
        return r;
    }
    if (c->timed_out || code == 124 || code == 137) {
        log_call(c->persona, c->t.name, what, "too long", detail);
        return fmt("On %s it took longer than %s seconds and was ended.", shown(&c->t),
                   c->kind == T_RUN ? RUN_SECS : LOOK_SECS);
    }
    if (c->kind == T_READ && !c->step) {
        char where[MAX_PATH_ARG + 1] = "";
        const char *at = out ? out : "";
        sx_next_line(&at, where, sizeof where);
        sx_trim(where);
        if (where[0] != '/') {
            log_call(c->persona, c->t.name, what, "not found", detail);
            return fmt("Can't find %s on %s.", c->arg, shown(&c->t));
        }
        const char *never = files_never_anywhere(where);
        if (never) {
            log_call(c->persona, c->t.name, what, "refused", where);
            return fmt("Not allowed: %s leads to %s, which can never be read, %s. Don't look for another way; tell "
                       "the user.", c->arg, where, never);
        }
        snprintf(c->arg, sizeof c->arg, "%s", where);
        c->step = 1;
        return NULL;
    }
    char *text = cut(clean(out ? out : ""));
    char *r;
    if (c->kind == T_RUN) {
        char outcome[24];
        snprintf(outcome, sizeof outcome, "exit %d", code);
        log_call(c->persona, c->t.name, what, outcome, detail);
        r = fmt("On %s, exit code %d:\n%s", shown(&c->t), code, *text ? text : "(it printed nothing)");
    } else {
        log_call(c->persona, c->t.name, what, code == 0 ? "ok" : "failed", detail);
        r = fmt("%s:\n%s", c->t.here ? "This computer" : c->t.name, *text ? text : "(nothing)");
    }
    free(text);
    return r;
}

static void step(Call *c);

static void finished(SxApp *app, int code, const char *out, void *data)
{
    Call *c = data;
    if (c->timer)
        sx_after_cancel(app, c->timer);
    c->timer = 0;
    RUNNING = 0;
    char *r = after(c, code, out);
    if (!r) {
        step(c);
        return;
    }
    c->done(r, c->data);
    call_free(c);
}

/* it takes too long: ended (all it started) */
static void too_long(SxApp *app, void *data)
{
    (void) app;
    Call *c = data;
    c->timer = 0;
    c->timed_out = 1;
    if (c->pid > 0)
        kill(-c->pid, SIGTERM);
}

/* c's step now, in the background */
static void step(Call *c)
{
    static Argv a;
    int secs;
    if (!step_argv(c, &a, 0, &secs)) {
        c->done(strdup("It couldn't be started (too long)."), c->data);
        call_free(c);
        return;
    }
    pid_t pid = sx_run_async(c->app, a.v, NULL, NULL, SX_RUN_STDERR, finished, c);
    if (pid < 0) {
        c->done(strdup("It couldn't be started."), c->data);
        call_free(c);
        return;
    }
    RUNNING = c->pid = pid;
    c->timer = sx_after(c->app, secs * 1000, too_long, c);
}

/* ---- for the chat and jobs ---- */
SxJson *machines_tools(const char *machines, int with_run)
{
    char have[16][64];
    int n = usable(machines, have, 16);
    if (!n)
        return NULL;
    SxJson *names = sx_json_new_array();
    for (int i = 0; i < n; i++)
        sx_json_push(names, sx_json_new_string(have[i]));
    char *enums = sx_json_write(names, 0);
    sx_json_free(names);
    if (!enums)
        return NULL;
    char *m = fmt("\"machine\": {\"type\": \"string\", \"enum\": %s, \"description\": \"Which machine (here = this "
                  "computer).\"}", enums);
    free(enums);
    char *text = fmt(
        "["
        "{\"type\": \"function\", \"function\": {\"name\": \"machine_info\", \"description\": \"A machine's name, "
        "system, kernel, uptime, memory and disks.\", \"parameters\": {\"type\": \"object\", \"properties\": {%s}, "
        "\"required\": [\"machine\"]}}},"
        "{\"type\": \"function\", \"function\": {\"name\": \"machine_packages\", \"description\": \"Installed "
        "packages on a machine whose name contains a text, with their versions.\", \"parameters\": {\"type\": "
        "\"object\", \"properties\": {%s, \"name\": {\"type\": \"string\", \"description\": \"Part of the package "
        "name; empty: all.\"}}, \"required\": [\"machine\"]}}},"
        "{\"type\": \"function\", \"function\": {\"name\": \"machine_ports\", \"description\": \"What listens on a "
        "machine's network ports.\", \"parameters\": {\"type\": \"object\", \"properties\": {%s}, \"required\": "
        "[\"machine\"]}}},"
        "{\"type\": \"function\", \"function\": {\"name\": \"machine_processes\", \"description\": \"What runs on a "
        "machine, busiest first.\", \"parameters\": {\"type\": \"object\", \"properties\": {%s}, \"required\": "
        "[\"machine\"]}}},"
        "{\"type\": \"function\", \"function\": {\"name\": \"machine_read\", \"description\": \"Read a text file on a "
        "machine, or list a folder.\", \"parameters\": {\"type\": \"object\", \"properties\": {%s, \"path\": "
        "{\"type\": \"string\", \"description\": \"Full path; ~ is that machine's home.\"}, \"lines\": {\"type\": "
        "\"integer\", \"description\": \"How many lines (default 300).\"}, \"from_end\": {\"type\": \"boolean\", "
        "\"description\": \"The last lines instead of the first (logs).\"}}, \"required\": [\"machine\", "
        "\"path\"]}}}"
        "]",
        m, m, m, m, m);
    if (with_run) {                 /* a command: only where someone can say yes (not in jobs) */
        char *more = fmt(
            "%.*s,{\"type\": \"function\", \"function\": {\"name\": \"machine_run\", \"description\": \"Run a shell "
            "command on a machine as the user. The user sees the exact command and has to say yes first. Not as "
            "root: for root, give the user the command.\", \"parameters\": {\"type\": \"object\", \"properties\": "
            "{%s, \"command\": {\"type\": \"string\", \"description\": \"The command.\"}}, \"required\": "
            "[\"machine\", \"command\"]}}}]",
            (int) strlen(text) - 1, text, m);       /* the list without its "]", then this one */
        free(text);
        text = more;
    }
    free(m);
    SxJson *defs = sx_json_parse(text, (size_t) -1, NULL);
    free(text);
    return defs;
}

int machines_is_tool(const char *name)
{
    return kind_of(name) >= 0;
}

int machines_is_run(const char *name)
{
    return kind_of(name) == T_RUN;
}

char *machines_describe(const char *name, const char *arguments)
{
    SxJson *a = sx_json_parse(arguments && *arguments ? arguments : "{}", (size_t) -1, NULL);
    const char *m = sx_json_str_or(sx_json_get(a, "machine"), "?");
    char where[80];
    snprintf(where, sizeof where, "%s", !strcmp(m, "here") ? "This computer" : m);
    char *s;
    switch (kind_of(name)) {
    case T_INFO:
        s = fmt("%s: system", where);
        break;
    case T_PACKAGES: {
        const char *n = sx_json_str_or(sx_json_get(a, "name"), "");
        s = *n ? fmt("%s: packages \"%.60s\"", where, n) : fmt("%s: packages", where);
        break;
    }
    case T_PORTS:
        s = fmt("%s: ports", where);
        break;
    case T_PROCESSES:
        s = fmt("%s: programs", where);
        break;
    case T_READ:
        s = fmt("%s: %s %.300s", where, sx_json_bool(sx_json_get(a, "from_end"), 0) ? "end of" : "read",
                sx_json_str_or(sx_json_get(a, "path"), ""));
        break;
    case T_RUN:
        s = fmt("%s: run %.300s", where, sx_json_str_or(sx_json_get(a, "command"), ""));
        break;
    default:
        s = strdup(name ? name : "");
        break;
    }
    sx_json_free(a);
    return s;
}

void machines_look(SxApp *app, const Persona *p, const char *name, const char *arguments, MachinesDone done,
                   void *data)
{
    Call *c = calloc(1, sizeof *c);
    char *why = NULL;
    if (!c) {
        done(strdup("No memory."), data);
        return;
    }
    if (!prepare(p, name, arguments, c, &why) || c->kind == T_RUN) {
        done(why ? why : strdup("Not a looking tool."), data);
        call_free(c);
        return;
    }
    c->app = app, c->done = done, c->data = data;
    STOPPED = 0;
    step(c);
}

char *machines_look_now(const Persona *p, const char *name, const char *arguments)
{
    Call c;
    char *why = NULL;
    if (!prepare(p, name, arguments, &c, &why) || c.kind == T_RUN) {
        free(c.command);
        return why ? why : strdup("Not a looking tool.");
    }
    STOPPED = 0;
    for (;;) {
        static Argv a;
        int secs;
        if (!step_argv(&c, &a, 1, &secs))
            return strdup("It couldn't be started (too long).");
        char *out = NULL;
        int code = sx_run(a.v, NULL, NULL, SX_RUN_STDERR, &out);
        char *r = after(&c, code, out);
        sx_run_free(out);
        if (r)
            return r;
    }
}

/* what in a command is on the never-list ("" nothing): its words that look like paths or names */
static void touches(const char *command, char *out, size_t n)
{
    char copy[MAX_COMMAND + 1];
    *out = 0;
    snprintf(copy, sizeof copy, "%s", command);
    for (char *save = NULL, *w = strtok_r(copy, " \t\n\"'`;|&<>(){}=,", &save); w;
         w = strtok_r(NULL, " \t\n\"'`;|&<>(){}=,", &save)) {
        char path[MAX_COMMAND + 4];
        snprintf(path, sizeof path, "%s%s", w[0] == '/' ? "" : "/", w[0] == '~' ? w + 1 : w);
        if (files_never_anywhere(path) && !strstr(out, w)) {
            size_t l = strlen(out);
            snprintf(out + l, n - l, "%s%s", l ? ", " : "", w);
        }
    }
}

MachinesRun *machines_prepare(const Persona *p, const char *arguments, char **answer, char **title, char **message)
{
    *answer = *title = *message = NULL;
    MachinesRun *r = calloc(1, sizeof *r);
    if (!r) {
        *answer = strdup("No memory.");
        return NULL;
    }
    if (!p->machine_commands) {     /* Look only: no command, whatever the model asks */
        SxJson *a = sx_json_parse(arguments && *arguments ? arguments : "{}", (size_t) -1, NULL);
        log_call(p->name, sx_json_str_or(sx_json_get(a, "machine"), "?"), NAMES[T_RUN], "look only",
                 sx_json_str_or(sx_json_get(a, "command"), ""));
        sx_json_free(a);
        *answer = strdup("Not allowed: you may only look at the machines, not run commands. Give the user the command "
                         "instead.");
        free(r);
        return NULL;
    }
    if (!prepare(p, "machine_run", arguments, &r->c, answer)) {
        if (!*answer)
            *answer = strdup("It can't be run.");
        free(r->c.command);
        free(r);
        return NULL;
    }
    char hit[600];
    touches(r->c.command, hit, sizeof hit);
    *title = r->c.t.here ? fmt(_("%s wants to run this here"), p->name)
                         : fmt(_("%s wants to run this on %s"), p->name, r->c.t.name);
    if (*hit)
        *message = fmt("%s\n\n%s %s", r->c.command, _("It touches what's never read:"), hit);
    else
        *message = strdup(r->c.command);
    return r;
}

void machines_go(SxApp *app, MachinesRun *r, int yes, MachinesDone done, void *data)
{
    Call *c = calloc(1, sizeof *c);
    if (!c) {
        free(r->c.command);
        free(r);
        done(strdup("No memory."), data);
        return;
    }
    *c = r->c;
    free(r);
    if (!yes) {
        log_call(c->persona, c->t.name, NAMES[T_RUN], "no", c->command);
        call_free(c);
        done(strdup("The user said no; it was not run. Don't try another way; ask what they want instead."), data);
        return;
    }
    c->app = app, c->done = done, c->data = data;
    STOPPED = 0;
    step(c);
}

char *machines_refuse(const Persona *p, const char *arguments)
{
    SxJson *a = sx_json_parse(arguments && *arguments ? arguments : "{}", (size_t) -1, NULL);
    log_call(p->name, sx_json_str_or(sx_json_get(a, "machine"), "?"), NAMES[T_RUN], "job: no",
             sx_json_str_or(sx_json_get(a, "command"), ""));
    sx_json_free(a);
    return strdup("Not run: in a job nobody can say yes. Give the user the command instead.");
}

/* ---- its key ---- */
int machines_key_line(char *out, size_t n)
{
    char key[1100], pub[1200], line[2000] = "";
    key_path(key, sizeof key);
    snprintf(pub, sizeof pub, "%s.pub", key);
    if (access(key, R_OK) != 0)
        return 0;
    FILE *f = fopen(pub, "re");
    if (!f)
        return 0;
    int ok = fgets(line, sizeof line, f) != NULL;
    fclose(f);
    sx_trim(line);
    if (!ok || strncmp(line, "ssh-", 4))
        return 0;
    snprintf(out, n, "restrict,pty %s", line);
    return 1;
}

int machines_key_make(char *why, size_t n)
{
    char key[1100], dir[1100], comment[300], host[256] = "";
    *why = 0;
    key_path(key, sizeof key);
    if (access(key, F_OK) == 0) {   /* there already: never replaced; its .pub made again when it's gone */
        char line[2100], pub[1200];
        if (machines_key_line(line, sizeof line))
            return 0;
        snprintf(pub, sizeof pub, "%s.pub", key);
        char *argv[] = { "ssh-keygen", "-y", "-f", key, NULL }, *out = NULL;
        int code = sx_run(argv, NULL, NULL, SX_RUN_QUIET, &out);
        FILE *f = code == 0 && out && !strncmp(out, "ssh-", 4) ? fopen(pub, "we") : NULL;
        if (f) {
            fputs(out, f);
            fclose(f);
        }
        sx_run_free(out);
        if (!f || !machines_key_line(line, sizeof line)) {
            snprintf(why, n, _("~/%s isn't a key without a passphrase: move it away first"), KEY_FILE);
            return 1;
        }
        return 0;
    }
    snprintf(dir, sizeof dir, "%s", key);
    char *slash = strrchr(dir, '/');
    if (slash)
        *slash = 0;
    if (sx_mkdirs(dir, 0700) != 0 && access(dir, W_OK) != 0) {
        snprintf(why, n, _("Can't make %s"), dir);
        return 1;
    }
    gethostname(host, sizeof host - 1);
    snprintf(comment, sizeof comment, "aicove-machines@%s", *host ? host : "here");
    char *argv[] = { "ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-C", comment, "-f", key, NULL }, *out = NULL;
    int code = sx_run(argv, NULL, NULL, SX_RUN_STDERR, &out);
    if (code != 0) {
        char said[300];
        snprintf(said, sizeof said, "%s", out ? out : "");
        sx_trim(said);
        snprintf(why, n, _("No key made: %s"), *said ? said : _("ssh-keygen didn't start"));
    }
    sx_run_free(out);
    return code != 0;
}

void machines_stop(void)
{
    if (RUNNING > 0) {
        STOPPED = 1;
        kill(-RUNNING, SIGTERM);
    }
}
