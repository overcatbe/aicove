/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Running a program and getting what it said, the same way everywhere (before: a fork, a pipe and
 * a read loop written out again in every program, nine times in slynxsys alone):
 *
 *   sx_run(argv, input, dir, flags, &out)
 *        waits for it; its exit code (0 … 255), 127 when it can't be started, -1 when it couldn't
 *        be run at all or was ended by a signal. out (may be NULL): everything it printed,
 *        always a string (malloc'd, free it with sx_run_free)
 *   sx_run_async(app, argv, input, dir, flags, done, data)
 *        the same in the background: done(app, code, out, data) from the main loop when it has
 *        ended; out is freed after done. Returns its process group (to end it early:
 *        kill(-pid, SIGTERM)), or -1
 *   sx_next_line(&pos, line, n)
 *        through what it said a line at a time: for (const char *p = out; sx_next_line(&p, l, n);)
 *
 * The exit code comes even in a program that ignores SIGCHLD (slynx-wm, slynxbar, millerSX do,
 * so the programs they start are never zombies; the system then forgets every child's exit code at
 * once): a small middle process of ours waits for it and passes the code on through a pipe of its
 * own. Before, millerSX had worked round that twice by hand (root.c, ops.c).
 *
 * Never through a shell: argv as it is. input (may be NULL) goes to its stdin, written by a small
 * writer process of its own, so a program that answers before it has read everything can't jam
 * us, and a program that doesn't read it can't kill us with SIGPIPE. dir: where it runs (NULL:
 * here). flags: SX_RUN_STDERR also takes what it says on stderr (2>&1), SX_RUN_QUIET throws it away
 * (2>/dev/null), else it goes to ours (the session log). None of our files stays open in it (our X connection!). What it printed is wiped
 * before it's freed: gpg's answers are passwords. */
#define _GNU_SOURCE
#include "slynx.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#define KEEP_MAX (8 << 20)          /* more than 8 MB said: the oldest half goes (the end matters) */

typedef struct {
    pid_t pid;                      /* the middle process (and the group: kill(-pid)) */
    int fd, code_fd;
    char *buf;
    size_t len, cap;
    SxRunDone done;
    void *data;
} Run;

/* the next line of *pos into line (without its newline, cut to n); 0 at the end */
int sx_next_line(const char **pos, char *line, size_t n)
{
    const char *p = *pos;
    if (!p || !*p)
        return 0;
    size_t k = strcspn(p, "\n");
    snprintf(line, n, "%.*s", (int) (k < n ? k : n - 1), p);
    *pos = p[k] ? p + k + 1 : p + k;
    return 1;
}

void sx_run_free(char *out)
{
    if (out) {
        explicit_bzero(out, strlen(out));
        free(out);
    }
}

/* input into fd by a grandchild of ours (nobody has to wait for it), then fd closed here */
static void feed(int fd, const char *input)
{
    if (input && *input) {
        pid_t w = fork();
        if (w == 0) {
            if (fork() == 0) {
                signal(SIGPIPE, SIG_DFL);
                size_t n = strlen(input);
                for (size_t off = 0; off < n;) {
                    ssize_t k = write(fd, input + off, n - off);
                    if (k <= 0)
                        break;
                    off += (size_t) k;
                }
                _exit(0);
            }
            _exit(0);
        }
        if (w > 0)
            while (waitpid(w, NULL, 0) < 0 && errno == EINTR)
                ;
    }
    close(fd);
}

/* every file of ours closed in the middle process but these three (it lives as long as the program:
 * our X connection, inotify, other jobs' pipes must not stay open through it) */
void sx_close_from(int fd)
{
#ifdef SYS_close_range
    if (syscall(SYS_close_range, (unsigned) fd, ~0U, 0) == 0)
        return;
#endif
    long max = sysconf(_SC_OPEN_MAX);   /* a kernel without close_range (before 5.9): one by one */
    if (max < 0 || max > 65536)
        max = 65536;
    for (long i = fd; i < max; i++)
        close((int) i);
}

static void close_all_but(int a, int b, int c)
{
    DIR *d = opendir("/proc/self/fd");
    if (!d) {
        for (int fd = 3; fd < 1024; fd++)
            if (fd != a && fd != b && fd != c)
                close(fd);
        return;
    }
    int self = dirfd(d), list[1024], n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < 1024) {
        int fd = atoi(e->d_name);
        if (fd > 2 && fd != self && fd != a && fd != b && fd != c)
            list[n++] = fd;
    }
    closedir(d);
    for (int i = 0; i < n; i++)
        close(list[i]);
}

/* The middle process: starts the program with its output on a pipe of its own, passes on what it
 * says, waits for it, then gives its exit code. Once the program has ended, what's left is passed on
 * and our side is closed, even when something it started (a service: rc.sshd start) still holds
 * that pipe: "done" never waits for a service that runs on. */
static void middle(char *const argv[], const int in[2], int out_w, int code_w, const char *dir, int flags)
{
    setpgid(0, 0);                          /* kill(-m) ends it and the program together */
    signal(SIGCHLD, SIG_DFL);               /* we wait for it, whatever our parent does */
    signal(SIGPIPE, SIG_DFL);
    int rel[2];
    pid_t p = pipe2(rel, O_CLOEXEC) == 0 ? fork() : -1;
    if (p == 0) {
        int nul = open("/dev/null", O_RDWR);
        dup2(in[0] >= 0 ? in[0] : nul, 0);
        dup2(rel[1], 1);
        if (flags & SX_RUN_STDERR)
            dup2(rel[1], 2);
        else if ((flags & SX_RUN_QUIET) && nul >= 0)
            dup2(nul, 2);
        sx_close_from(3);                   /* nothing of ours (the X connection) */
        if (dir && chdir(dir) != 0)
            _exit(127);
        execvp(argv[0], argv);
        _exit(127);
    }
    int c = -1;
    if (p > 0) {
        close(rel[1]);
        close_all_but(rel[0], out_w, code_w);
        char buf[65536];
        int ended = 0, st = 0;
        for (;;) {
            struct pollfd pf = { rel[0], POLLIN, 0 };
            int r = poll(&pf, 1, ended ? 0 : 200);
            if (r > 0) {
                ssize_t k = read(rel[0], buf, sizeof buf);
                if (k <= 0)
                    break;                  /* everyone let go of it */
                for (ssize_t off = 0; off < k;) {
                    ssize_t w = write(out_w, buf + off, (size_t) (k - off));
                    if (w <= 0)
                        _exit(0);           /* our parent went */
                    off += w;
                }
                continue;
            }
            if (r < 0 && errno == EINTR)
                continue;
            if (ended || r < 0)
                break;                      /* it ended and nothing more is waiting */
            if (waitpid(p, &st, WNOHANG) == p)
                ended = 1;                  /* once more round: what's left in the pipe */
        }
        if (!ended)
            while (waitpid(p, &st, 0) < 0 && errno == EINTR)
                ;
        c = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    }
    close(out_w);                           /* the end of what it said, for our parent */
    if (write(code_w, &c, sizeof c) != (ssize_t) sizeof c) { /* the parent went: nobody asks */ }
    _exit(0);
}

/* the program started under a middle process that waits for it: what it says on *out_fd, its exit
 * code (4 bytes) on *code_fd when it ends. The middle process's pid (its own process group), or -1 */
static pid_t start(char *const argv[], const char *input, const char *dir, int flags, int *out_fd, int *code_fd)
{
    int in[2] = { -1, -1 }, out[2], code[2];
    if (pipe2(out, O_CLOEXEC))
        return -1;
    if (pipe2(code, O_CLOEXEC)) {
        close(out[0]), close(out[1]);
        return -1;
    }
    if (input && *input && pipe2(in, O_CLOEXEC)) {
        close(out[0]), close(out[1]), close(code[0]), close(code[1]);
        return -1;
    }
    pid_t m = fork();
    if (m == 0)                             /* the middle process: never returns */
        middle(argv, in, out[1], code[1], dir, flags);
    close(out[1]);
    close(code[1]);
    if (in[0] >= 0)
        close(in[0]);
    if (m < 0) {
        close(out[0]), close(code[0]);
        if (in[1] >= 0)
            close(in[1]);
        return -1;
    }
    setpgid(m, m);                          /* also from here: whichever runs first */
    if (in[1] >= 0)
        feed(in[1], input);
    *out_fd = out[0];
    *code_fd = code[0];
    return m;
}

/* k more bytes room in r->buf; the oldest half dropped beyond KEEP_MAX */
static void room(Run *r)
{
    if (r->len + 4097 <= r->cap)
        return;
    if (r->cap >= KEEP_MAX) {
        size_t half = r->len / 2;
        explicit_bzero(r->buf, half);
        memmove(r->buf, r->buf + half, r->len - half);
        r->len -= half;
        return;
    }
    size_t cap = r->cap ? r->cap * 2 : 8192;
    char *b = malloc(cap);
    if (!b)
        return;
    if (r->buf) {
        memcpy(b, r->buf, r->len);
        explicit_bzero(r->buf, r->cap);     /* no copy of it left behind in freed memory */
        free(r->buf);
    }
    r->buf = b, r->cap = cap;
}

/* one read; 0 when it has ended (EOF or an error) */
static int take(Run *r)
{
    room(r);
    if (r->len + 1 >= r->cap)
        return 0;
    ssize_t k = read(r->fd, r->buf + r->len, r->cap - r->len - 1);
    if (k < 0 && errno == EINTR)
        return 1;
    if (k <= 0)
        return 0;
    r->len += (size_t) k;
    return 1;
}

/* it has said everything: its exit code (from the middle process); r->buf a string */
static int finish(Run *r)
{
    close(r->fd);
    int c = -1;
    ssize_t k;
    while ((k = read(r->code_fd, &c, sizeof c)) < 0 && errno == EINTR)
        ;
    if (k != (ssize_t) sizeof c)
        c = -1;
    close(r->code_fd);
    waitpid(r->pid, NULL, 0);               /* the middle one (ECHILD when SIGCHLD is ignored: fine) */
    if (!r->buf)
        r->buf = calloc(1, 1);
    else
        r->buf[r->len] = 0;
    return c;
}

int sx_run(char *const argv[], const char *input, const char *dir, int flags, char **out)
{
    if (out)
        *out = NULL;
    Run r = { 0 };
    r.pid = start(argv, input, dir, flags, &r.fd, &r.code_fd);
    if (r.pid < 0)
        return -1;
    while (take(&r))
        ;
    int code = finish(&r);
    if (out)
        *out = r.buf;
    else
        sx_run_free(r.buf);
    return code;
}

static void ready(SxApp *app, void *data)
{
    Run *r = data;
    if (take(r))
        return;
    sx_unwatch(app, r->fd);
    int code = finish(r);
    if (r->done)
        r->done(app, code, r->buf, r->data);
    sx_run_free(r->buf);
    free(r);
}

pid_t sx_run_async(SxApp *app, char *const argv[], const char *input, const char *dir, int flags, SxRunDone done,
                   void *data)
{
    Run *r = calloc(1, sizeof *r);
    if (!r)
        return -1;
    r->pid = start(argv, input, dir, flags, &r->fd, &r->code_fd);
    if (r->pid < 0) {
        free(r);
        return -1;
    }
    r->done = done, r->data = data;
    if (!sx_watch(app, r->fd, ready, r)) {  /* no room to watch it: say so rather than never finish */
        kill(-r->pid, SIGTERM);
        close(r->fd);
        close(r->code_fd);
        free(r);
        return -1;
    }
    return r->pid;
}
