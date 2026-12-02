/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Starting programs, the same way from every slynx program (the WM, the menu, slynxcontrol, the
 * bar, millerSX, slynx-power …), so a program never starts from one and not from another:
 *
 *   sx_spawn(argv, dir)           detached: a double fork (no zombie, nobody has to wait), its own
 *                                 session, signals as a fresh program has them, no file of ours
 *                                 left open in it (our X connection!), input from /dev/null, its
 *                                 output where ours goes (the session log), in dir, else your home
 *   sx_spawn_sh(cmd, dir)         the same through /bin/sh -c
 *   sx_spawn_terminal(argv, dir)  in your terminal (argv NULL: just the terminal)
 *   sx_terminal()                 which: $TERMINAL if it's there, else slynxterm, else xterm
 *   sx_in_path(prog)              installed? (a path, or a name found in $PATH)
 *   sx_which(prog, out, n)        where it is (also sbin and ~/bin, which a PATH may lack)
 *   sx_proc_running(name)         a process of that name is running (the kernel keeps 15 letters) */
#define _GNU_SOURCE
#include "slynx.h"
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* where prog is: a path as it is, else your PATH, then the usual places a user's PATH may lack (the
 * sbin folders, where Slackware keeps services and tools), then ~/bin; 1 found (full path in out) */
int sx_which(const char *prog, char *out, size_t n)
{
    if (!prog || !*prog)
        return 0;
    if (strchr(prog, '/')) {
        if (out)
            snprintf(out, n, "%s", prog);
        return access(prog, X_OK) == 0;
    }
    const char *path = getenv("PATH"), *home = getenv("HOME");
    char buf[8192];
    snprintf(buf, sizeof buf, "%s:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:%s/bin",
             path && *path ? path : "", home ? home : "/nonexistent");
    char *save = NULL;
    for (char *d = strtok_r(buf, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
        char full[4200];
        snprintf(full, sizeof full, "%s/%s", d, prog);
        if (access(full, X_OK) == 0) {
            if (out)
                snprintf(out, n, "%s", full);
            return 1;
        }
    }
    return 0;
}

int sx_in_path(const char *prog)
{
    return sx_which(prog, NULL, 0);
}

int sx_proc_running(const char *name)
{
    DIR *d = opendir("/proc");
    if (!d)
        return 0;
    struct dirent *e;
    int found = 0;
    while (!found && (e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9')
            continue;
        char p[300], comm[64] = "";
        snprintf(p, sizeof p, "/proc/%s/comm", e->d_name);
        FILE *f = fopen(p, "r");
        if (!f)
            continue;
        if (fgets(comm, sizeof comm, f)) {
            comm[strcspn(comm, "\n")] = 0;
            found = !strncmp(comm, name, 15) && strlen(comm) == (strlen(name) < 15 ? strlen(name) : 15);
        }
        if (found && strlen(name) > 15) {   /* the kernel kept 15 letters: the full name from its command line */
            char cl[300], arg0[4096] = "";
            snprintf(cl, sizeof cl, "/proc/%s/cmdline", e->d_name);
            FILE *c = fopen(cl, "r");
            size_t k = c ? fread(arg0, 1, sizeof arg0 - 1, c) : 0;
            if (c)
                fclose(c);
            arg0[k] = 0;
            const char *b = strrchr(arg0, '/');
            found = !strcmp(b ? b + 1 : arg0, name);
        }
        fclose(f);
    }
    closedir(d);
    return found;
}

/* s as one word for /bin/sh: in single quotes, a ' inside as '\'' (the only character that needs
 * care there). For every value put into a shell command: a name with a ' in it otherwise breaks
 * the command, or runs what follows it. "" when out is too small (better nothing than half). */
const char *sx_sh_quote(const char *s, char *out, size_t n)
{
    size_t k = 0;
    if (n < 3)
        return n ? (*out = 0, out) : out;
    out[k++] = '\'';
    for (; s && *s; s++) {
        if (*s == '\'') {
            if (k + 5 >= n)
                return *out = 0, out;
            memcpy(out + k, "'\\''", 4);
            k += 4;
        } else {
            if (k + 2 >= n)
                return *out = 0, out;
            out[k++] = *s;
        }
    }
    out[k++] = '\'';
    out[k] = 0;
    return out;
}

const char *sx_terminal(void)
{
    static char t[256];
    const char *env = getenv("TERMINAL");
    if (env && *env) {
        char first[256];                /* "xterm -bg black": its program */
        snprintf(first, sizeof first, "%s", env);
        first[strcspn(first, " ")] = 0;
        if (sx_in_path(first)) {
            snprintf(t, sizeof t, "%s", env);
            return t;
        }
    }
    return sx_in_path("slynxterm") ? "slynxterm" : "xterm";
}

/* in the grandchild: a clean start */
static void fresh(const char *dir)
{
    setsid();
    for (int s = 1; s < NSIG; s++)
        if (s != SIGKILL && s != SIGSTOP)
            signal(s, SIG_DFL);
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    int nul = open("/dev/null", O_RDONLY);  /* a program we start doesn't read our input */
    if (nul >= 0 && nul != 0) {
        dup2(nul, 0);
        close(nul);
    }
    long max = sysconf(_SC_OPEN_MAX);
    for (int fd = 3; fd < (max > 0 && max < 65536 ? max : 4096); fd++)
        close(fd);
    const char *home = getenv("HOME");
    if ((!dir || chdir(dir) != 0) && home && chdir(home) != 0 && chdir("/") != 0)
        _exit(1);
}

void sx_spawn(char *const argv[], const char *dir)
{
    if (!argv || !argv[0])
        return;
    pid_t p = fork();
    if (p == 0) {
        if (fork() == 0) {
            fresh(dir);
            execvp(argv[0], argv);
            _exit(127);
        }
        _exit(0);
    }
    if (p > 0)
        waitpid(p, NULL, 0);
}

void sx_spawn_sh(const char *cmd, const char *dir)
{
    char *argv[] = { "/bin/sh", "-c", (char *) cmd, NULL };
    sx_spawn(argv, dir);
}

void sx_spawn_terminal(char *const argv[], const char *dir)
{
    /* sh -c 'exec $TERMINAL "$@"' sh [-e prog args …]: the terminal's own options (a TERMINAL of
     * "xterm -bg black") stay words, the program's arguments stay as they are */
    char cmd[512];
    snprintf(cmd, sizeof cmd, "exec %s \"$@\"", sx_terminal());
    int n = 0;
    while (argv && argv[n])
        n++;
    char **v = calloc((size_t) n + 6, sizeof *v);
    v[0] = "/bin/sh", v[1] = "-c", v[2] = cmd, v[3] = "sh";
    int k = 4;
    if (n)
        v[k++] = "-e";
    for (int i = 0; i < n; i++)
        v[k++] = argv[i];
    sx_spawn(v, dir);
    free(v);
}
