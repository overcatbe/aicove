/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* What listens on this machine, from the kernel's own tables (Linux):
 *
 *   /proc/net/tcp, tcp6     the TCP sockets; "0A" in the state column is one that listens
 *   /proc/net/udp, udp6     the UDP ones: bound, so they take what comes
 *
 * Each has its address (127.0.0.1 or ::1: this machine only; 0.0.0.0 or ::: every network; else that
 * one address), its port, its owner's uid and its inode. The program behind it: the process whose
 * /proc/<pid>/fd has "socket:[inode]" — readable for your own; root's we can't see as you, so those
 * are named by what the port is known for (/etc/services: 22 ssh, 631 ipp …). */
#define _GNU_SOURCE
#include "ports.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <netdb.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* the kernel's hex address: 4 bytes (or 16) in the machine's order */
static int reach(const char *hex)
{
    size_t n = strlen(hex);
    int zero = 1;
    for (size_t i = 0; i < n; i++)
        zero &= hex[i] == '0';
    if (zero)
        return REACH_ALL;
    if (n == 8)                                 /* 0100007F: 127.0.0.1 */
        return !strcasecmp(hex + 6, "7F") ? REACH_LOCAL : REACH_ADDR;
    if (!strcmp(hex, "00000000000000000000000001000000"))   /* ::1 */
        return REACH_LOCAL;
    if (!strncmp(hex, "0000000000000000FFFF0000", 24))     /* ::ffff:a.b.c.d */
        return !strcasecmp(hex + 30, "7F") ? REACH_LOCAL : REACH_ADDR;
    return REACH_ADDR;
}

static void addr_text(const char *hex, char *out, size_t n)
{
    if (strlen(hex) == 8) {
        unsigned b[4];
        for (int i = 0; i < 4; i++)
            sscanf(hex + 2 * (3 - i), "%2x", &b[i]);
        snprintf(out, n, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    } else if (strlen(hex) == 32) {     /* four 32-bit words, each in the machine's order */
        unsigned char b[16];
        for (int w = 0; w < 4; w++)
            for (int i = 0; i < 4; i++) {
                unsigned x;
                sscanf(hex + w * 8 + 2 * (3 - i), "%2x", &x);
                b[w * 4 + i] = (unsigned char) x;
            }
        if (!inet_ntop(AF_INET6, b, out, (socklen_t) n))
            snprintf(out, n, "IPv6");
    } else {
        snprintf(out, n, "?");
    }
}

/* socket inode → the program (only processes we may look into) */
typedef struct {
    unsigned long inode;
    int pid;
} Owner;
static Owner OWNERS[4096];
static int N_OWNERS;

static void read_owners(void)
{
    N_OWNERS = 0;
    DIR *d = opendir("/proc");
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)) && N_OWNERS < 4096) {
        if (!isdigit((unsigned char) e->d_name[0]))
            continue;
        char fdd[300];
        snprintf(fdd, sizeof fdd, "/proc/%s/fd", e->d_name);
        DIR *f = opendir(fdd);
        if (!f)
            continue;                   /* not ours: root's, another user's */
        struct dirent *g;
        while ((g = readdir(f)) && N_OWNERS < 4096) {
            char link[600], to[128];
            snprintf(link, sizeof link, "%s/%s", fdd, g->d_name);
            ssize_t k = readlink(link, to, sizeof to - 1);
            if (k <= 0)
                continue;
            to[k] = 0;
            unsigned long ino;
            if (sscanf(to, "socket:[%lu]", &ino) == 1)
                OWNERS[N_OWNERS++] = (Owner) { ino, atoi(e->d_name) };
        }
        closedir(f);
    }
    closedir(d);
}

static void program_of(unsigned long inode, char *out, size_t n)
{
    *out = 0;
    for (int i = 0; i < N_OWNERS; i++)
        if (OWNERS[i].inode == inode) {
            char p[64];
            snprintf(p, sizeof p, "/proc/%d/comm", OWNERS[i].pid);
            FILE *f = fopen(p, "r");
            if (f) {
                if (fgets(out, (int) n, f))
                    out[strcspn(out, "\n")] = 0;
                fclose(f);
            }
            return;
        }
}

static void read_table(const char *path, int tcp, int six, Port *out, int max, int *n)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[512];
    if (!fgets(line, sizeof line, f)) {             /* the heading */
        fclose(f);
        return;
    }
    while (fgets(line, sizeof line, f) && *n < max) {
        char local[64], remote[64], st[8];
        unsigned uid;
        unsigned long inode;
        if (sscanf(line, " %*d: %63s %63s %7s %*s %*s %*s %u %*d %lu", local, remote, st, &uid, &inode) != 5)
            continue;
        if (tcp ? strcmp(st, "0A") != 0 : strcmp(st, "07") != 0)
            continue;                   /* TCP: only the ones that listen; UDP: not the ones talking to one peer */
        char *colon = strchr(local, ':');
        if (!colon)
            continue;
        *colon = 0;
        unsigned port;
        if (sscanf(colon + 1, "%x", &port) != 1 || !port)
            continue;
        /* the same port on v4 and v6: one line */
        int dup = 0;
        for (int i = 0; i < *n; i++)
            if (out[i].port == (int) port && out[i].tcp == tcp && out[i].inode != inode &&
                out[i].reach == reach(local) && out[i].reach != REACH_ADDR) {
                out[i].six |= six;
                dup = 1;
            }
        if (dup)
            continue;
        Port *p = &out[(*n)++];
        memset(p, 0, sizeof *p);
        p->port = (int) port;
        p->tcp = tcp;
        p->six = six;
        p->reach = reach(local);
        p->inode = inode;
        p->uid = (int) uid;
        addr_text(local, p->addr, sizeof p->addr);
        struct passwd *pw = getpwuid(uid);
        snprintf(p->user, sizeof p->user, "%s", pw ? pw->pw_name : "?");
        program_of(inode, p->program, sizeof p->program);
        struct servent *se = getservbyport(htons((unsigned short) port), tcp ? "tcp" : "udp");
        snprintf(p->known, sizeof p->known, "%s", se ? se->s_name : "");
    }
    fclose(f);
}

static int by_port(const void *a, const void *b)
{
    const Port *x = a, *y = b;
    if (x->reach != y->reach)
        return y->reach - x->reach;     /* the open ones first */
    return x->port - y->port;
}

int ports_read(Port *out, int max)
{
    read_owners();
    int n = 0;
    read_table("/proc/net/tcp", 1, 0, out, max, &n);
    read_table("/proc/net/tcp6", 1, 1, out, max, &n);
    read_table("/proc/net/udp", 0, 0, out, max, &n);
    read_table("/proc/net/udp6", 0, 1, out, max, &n);
    qsort(out, (size_t) n, sizeof *out, by_port);
    return n;
}
