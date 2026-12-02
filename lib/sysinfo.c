/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* What the machine is made of, and how it's doing, from the kernel alone (readable without root):
 *
 *   machine   /sys/class/dmi/id: sys_vendor, product_name, board_name, bios_version, bios_date
 *   system    /etc/os-release (or /etc/slackware-version), uname, /proc/uptime
 *   CPU       /proc/cpuinfo (model, threads, cores = distinct physical/core ids, MHz now),
 *             cpufreq's cpuinfo_max_freq, the load from /proc/stat between two calls
 *   memory    /proc/meminfo: MemTotal, MemAvailable, SwapTotal, SwapFree
 *   disks     /sys/block (size, model, rotational), the mounted ones from /proc/mounts with statvfs
 *   sensors   every hwmon: temp*_input (with its label) and fan*_input */
#define _GNU_SOURCE
#include "sysinfo.h"
#include <dirent.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <pwd.h>
#include <time.h>
#include <unistd.h>

static void read_line(const char *path, char *out, size_t n)
{
    *out = 0;
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    if (fgets(out, (int) n, f))
        out[strcspn(out, "\n")] = 0;
    fclose(f);
    size_t k = strlen(out);
    while (k && out[k - 1] == ' ')
        out[--k] = 0;
}

static long long read_ll(const char *path)
{
    char b[64];
    read_line(path, b, sizeof b);
    return *b ? atoll(b) : -1;
}

void hw_read(HwInfo *h)
{
    static long long last_idle, last_total;
    memset(h, 0, sizeof *h);
    read_line("/sys/class/dmi/id/sys_vendor", h->vendor, sizeof h->vendor);
    read_line("/sys/class/dmi/id/product_name", h->product, sizeof h->product);
    read_line("/sys/class/dmi/id/board_name", h->board, sizeof h->board);
    read_line("/sys/class/dmi/id/bios_version", h->bios, sizeof h->bios);
    read_line("/sys/class/dmi/id/bios_date", h->bios_date, sizeof h->bios_date);
    /* the system's name */
    FILE *f = fopen("/etc/os-release", "r");
    char l[512];
    if (f) {
        while (fgets(l, sizeof l, f))
            if (!strncmp(l, "PRETTY_NAME=", 12)) {
                char *v = l + 12;
                v[strcspn(v, "\n")] = 0;
                if (*v == '"') {
                    v++;
                    v[strcspn(v, "\"")] = 0;
                }
                snprintf(h->os, sizeof h->os, "%s", v);
            }
        fclose(f);
    }
    if (!*h->os)
        read_line("/etc/slackware-version", h->os, sizeof h->os);
    struct utsname u;
    if (uname(&u) == 0)
        snprintf(h->kernel, sizeof h->kernel, "%.63s", u.release);
    double up = 0;
    f = fopen("/proc/uptime", "r");
    if (f) {
        if (fscanf(f, "%lf", &up) != 1)
            up = 0;
        fclose(f);
    }
    h->uptime = (long) up;
    /* CPU */
    f = fopen("/proc/cpuinfo", "r");
    int phys = -1;
    char seen[512][16];
    int n_seen = 0;
    double mhz_sum = 0;
    int mhz_n = 0;
    if (f) {
        while (fgets(l, sizeof l, f)) {
            char *c = strchr(l, ':');
            if (!c)
                continue;
            char *v = c + 1;
            while (*v == ' ')
                v++;
            v[strcspn(v, "\n")] = 0;
            if (!strncmp(l, "model name", 10) && !*h->cpu)
                snprintf(h->cpu, sizeof h->cpu, "%s", v);
            else if (!strncmp(l, "processor", 9))
                h->threads++;
            else if (!strncmp(l, "physical id", 11))
                phys = atoi(v);
            else if (!strncmp(l, "core id", 7) && n_seen < 512) {
                char key[16];
                snprintf(key, sizeof key, "%d:%d", phys, atoi(v));
                int dup = 0;
                for (int i = 0; i < n_seen; i++)
                    dup |= !strcmp(seen[i], key);
                if (!dup)
                    snprintf(seen[n_seen++], sizeof seen[0], "%s", key);
            } else if (!strncmp(l, "cpu MHz", 7)) {
                mhz_sum += atof(v);
                mhz_n++;
            }
        }
        fclose(f);
    }
    h->cores = n_seen ? n_seen : h->threads;
    h->mhz_now = mhz_n ? (int) (mhz_sum / mhz_n) : 0;
    long long mx = read_ll("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq");
    h->mhz_max = mx > 0 ? (int) (mx / 1000) : 0;
    /* load since the last call */
    h->load = -1;
    f = fopen("/proc/stat", "r");
    if (f) {
        long long us, ni, sy, id, io, irq, sirq, st;
        if (fscanf(f, "cpu %lld %lld %lld %lld %lld %lld %lld %lld", &us, &ni, &sy, &id, &io, &irq, &sirq, &st) == 8) {
            long long idle = id + io, total = us + ni + sy + id + io + irq + sirq + st;
            if (last_total && total > last_total)
                h->load = (int) (100 - 100 * (idle - last_idle) / (total - last_total));
            last_idle = idle;
            last_total = total;
        }
        fclose(f);
    }
    /* memory */
    f = fopen("/proc/meminfo", "r");
    if (f) {
        while (fgets(l, sizeof l, f)) {
            long long kb = 0;
            char k[32];
            if (sscanf(l, "%31[^:]: %lld", k, &kb) != 2)
                continue;
            if (!strcmp(k, "MemTotal"))
                h->mem_total = kb << 10;
            else if (!strcmp(k, "MemAvailable"))
                h->mem_avail = kb << 10;
            else if (!strcmp(k, "SwapTotal"))
                h->swap_total = kb << 10;
            else if (!strcmp(k, "SwapFree"))
                h->swap_free = kb << 10;
        }
        fclose(f);
    }
}

int hw_disks(HwDisk *d, int max)
{
    int n = 0;
    DIR *dir = opendir("/sys/block");
    if (!dir)
        return 0;
    struct dirent *e;
    while ((e = readdir(dir)) && n < max) {
        const char *b = e->d_name;
        if (b[0] == '.' || !strncmp(b, "loop", 4) || !strncmp(b, "ram", 3) || !strncmp(b, "zram", 4) ||
            !strncmp(b, "dm-", 3) || !strncmp(b, "sr", 2))
            continue;
        char p[300];
        snprintf(p, sizeof p, "/sys/block/%s/size", b);
        long long sectors = read_ll(p);
        if (sectors <= 0)
            continue;
        HwDisk *x = &d[n++];
        memset(x, 0, sizeof *x);
        snprintf(x->name, sizeof x->name, "%.31s", b);
        x->size = sectors * 512;
        snprintf(p, sizeof p, "/sys/block/%s/device/model", b);
        read_line(p, x->model, sizeof x->model);
        snprintf(p, sizeof p, "/sys/block/%s/queue/rotational", b);
        x->ssd = read_ll(p) == 0;
    }
    closedir(dir);
    return n;
}

int hw_mounts(HwMount *m, int max)
{
    int n = 0;
    FILE *f = fopen("/proc/mounts", "r");
    if (!f)
        return 0;
    char dev[256], dir[256], type[32];
    while (n < max && fscanf(f, "%255s %255s %31s %*s %*d %*d", dev, dir, type) == 3) {
        if (strncmp(dev, "/dev/", 5) || !strncmp(dev, "/dev/loop", 9))
            continue;                       /* real drives only */
        int dup = 0;
        for (int i = 0; i < n; i++)
            dup |= !strcmp(m[i].dev, dev);  /* the same partition mounted twice: once */
        if (dup)
            continue;
        struct statvfs s;
        if (statvfs(dir, &s) != 0)
            continue;
        HwMount *x = &m[n++];
        snprintf(x->dev, sizeof x->dev, "%.63s", dev);
        snprintf(x->dir, sizeof x->dir, "%.127s", dir);
        snprintf(x->type, sizeof x->type, "%.15s", type);
        x->size = (long long) s.f_blocks * (long long) s.f_frsize;
        x->free = (long long) s.f_bavail * (long long) s.f_frsize;
    }
    fclose(f);
    return n;
}

int hw_sensors(HwSensor *s, int max)
{
    int n = 0;
    glob_t g;
    if (glob("/sys/class/hwmon/hwmon[0-9]*", 0, NULL, &g) != 0)
        return 0;
    for (size_t i = 0; i < g.gl_pathc && n < max; i++) {
        char chip[48], p[400];
        snprintf(p, sizeof p, "%s/name", g.gl_pathv[i]);
        read_line(p, chip, sizeof chip);
        for (int fan = 0; fan < 2; fan++)
            for (int k = 1; k <= 16 && n < max; k++) {
                snprintf(p, sizeof p, "%s/%s%d_input", g.gl_pathv[i], fan ? "fan" : "temp", k);
                long long v = read_ll(p);
                if (v < 0 || (!fan && v == 0))
                    continue;
                HwSensor *x = &s[n++];
                snprintf(x->chip, sizeof x->chip, "%s", chip);
                snprintf(p, sizeof p, "%s/%s%d_label", g.gl_pathv[i], fan ? "fan" : "temp", k);
                read_line(p, x->label, sizeof x->label);
                x->fan = fan;
                x->hw = (int) i;
                x->value = fan ? (int) v : (int) ((v + 500) / 1000);
                /* its limits, when the chip says (System → Sensors colours its bar by them) */
                snprintf(p, sizeof p, "%s/%s%d_max", g.gl_pathv[i], fan ? "fan" : "temp", k);
                long long m = read_ll(p);
                x->high = m > 0 ? (fan ? (int) m : (int) ((m + 500) / 1000)) : 0;
                if (!fan && x->high > 200)
                    x->high = 0;            /* some NVMe disks say 65261 °C: no limit, really */
                x->crit = 0;
                if (!fan) {
                    snprintf(p, sizeof p, "%s/temp%d_crit", g.gl_pathv[i], k);
                    long long c = read_ll(p);
                    x->crit = c > 0 && c < 200000 ? (int) ((c + 500) / 1000) : 0;
                }
            }
    }
    globfree(&g);
    return n;
}

/* ---- live, light (sysinfo.h) ---- */
void hw_live(HwLive *l)
{
    static long long last_idle[HW_CORES + 1], last_total[HW_CORES + 1];
    static long long last_rx, last_tx;
    static struct timespec last_t;
    memset(l, 0, sizeof *l);
    l->cpu = -1;
    l->net_rx = l->net_tx = -1;
    l->hottest = -1;
    /* the CPU, all and each: /proc/stat's "cpu" and "cpuN" lines */
    FILE *f = fopen("/proc/stat", "r");
    char line[512];
    while (f && fgets(line, sizeof line, f)) {
        if (strncmp(line, "cpu", 3))
            break;                          /* the cpu lines come first */
        int idx = 0;                        /* 0: all of them, 1 + N: core N */
        char *p = line + 3;
        if (*p != ' ') {
            idx = 1 + atoi(p);
            if (idx > HW_CORES)
                continue;
        }
        while (*p && *p != ' ')
            p++;
        long long us, ni, sy, id, io, irq, sirq, st;
        if (sscanf(p, "%lld %lld %lld %lld %lld %lld %lld %lld", &us, &ni, &sy, &id, &io, &irq, &sirq, &st) != 8)
            continue;
        long long idle = id + io, total = us + ni + sy + id + io + irq + sirq + st;
        int pct = -1;
        if (last_total[idx] && total > last_total[idx])
            pct = (int) (100 - 100 * (idle - last_idle[idx]) / (total - last_total[idx]));
        last_idle[idx] = idle;
        last_total[idx] = total;
        if (idx == 0) {
            l->cpu = pct;
        } else {
            l->core[idx - 1] = pct < 0 ? 0 : pct;
            if (idx > l->cores)
                l->cores = idx;
        }
    }
    if (f)
        fclose(f);
    /* memory */
    f = fopen("/proc/meminfo", "r");
    while (f && fgets(line, sizeof line, f)) {
        long long kb = 0;
        char k[32];
        if (sscanf(line, "%31[^:]: %lld", k, &kb) != 2)
            continue;
        if (!strcmp(k, "MemTotal"))
            l->mem_total = kb << 10;
        else if (!strcmp(k, "MemAvailable"))
            l->mem_avail = kb << 10;
        else if (!strcmp(k, "SwapTotal"))
            l->swap_total = kb << 10;
        else if (!strcmp(k, "SwapFree"))
            l->swap_free = kb << 10;
    }
    if (f)
        fclose(f);
    /* the network: every interface but lo, bytes in and out, a rate since the last call */
    long long rx = 0, tx = 0;
    f = fopen("/proc/net/dev", "r");
    while (f && fgets(line, sizeof line, f)) {
        char *colon = strchr(line, ':');
        if (!colon)
            continue;
        *colon = 0;
        char *name = line;
        while (*name == ' ')
            name++;
        if (!strcmp(name, "lo"))
            continue;
        long long r, x, skip;
        if (sscanf(colon + 1, "%lld %lld %lld %lld %lld %lld %lld %lld %lld", &r, &skip, &skip, &skip, &skip, &skip,
                   &skip, &skip, &x) == 9) {
            rx += r;
            tx += x;
        }
    }
    if (f)
        fclose(f);
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    double dt = (double) (now.tv_sec - last_t.tv_sec) + (double) (now.tv_nsec - last_t.tv_nsec) / 1e9;
    if (last_t.tv_sec && dt > 0.05 && rx >= last_rx && tx >= last_tx) {
        l->net_rx = (long long) ((double) (rx - last_rx) / dt);
        l->net_tx = (long long) ((double) (tx - last_tx) / dt);
    }
    last_rx = rx, last_tx = tx, last_t = now;
    /* the hottest sensor */
    HwSensor s[HW_SENSORS];
    int n = hw_sensors(s, HW_SENSORS);
    for (int i = 0; i < n; i++)
        if (!s[i].fan && s[i].value > l->hottest && s[i].value < 200) {
            l->hottest = s[i].value;
            snprintf(l->hottest_name, sizeof l->hottest_name, "%.47s %.47s", s[i].chip, s[i].label);
        }
    /* the disk / is on */
    struct statvfs vs;
    if (statvfs("/", &vs) == 0) {
        l->root_size = (long long) vs.f_blocks * (long long) vs.f_frsize;
        l->root_free = (long long) vs.f_bavail * (long long) vs.f_frsize;
    }
}

/* whose: the name for a uid (a few remembered) */
static void user_name(int uid, char *out, size_t n)
{
    static struct { int uid; char name[32]; } seen[64];
    static int n_seen;
    for (int i = 0; i < n_seen; i++)
        if (seen[i].uid == uid) {
            snprintf(out, n, "%s", seen[i].name);
            return;
        }
    struct passwd *pw = getpwuid((uid_t) uid);
    if (pw)
        snprintf(out, n, "%s", pw->pw_name);
    else
        snprintf(out, n, "%d", uid);
    if (n_seen < 64) {
        seen[n_seen].uid = uid;
        snprintf(seen[n_seen].name, sizeof seen[0].name, "%s", out);
        n_seen++;
    }
}

int hw_procs(HwProc *p, int max)
{
    /* the CPU time each pid had at the last call: its share since then */
    static struct { int pid; unsigned long long ticks; } last[4096], now_t[4096];
    static int n_last;
    static struct timespec last_t;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    double dt = (double) (now.tv_sec - last_t.tv_sec) + (double) (now.tv_nsec - last_t.tv_nsec) / 1e9;
    int first = !last_t.tv_sec || dt <= 0.05;
    long hz = sysconf(_SC_CLK_TCK), page = sysconf(_SC_PAGESIZE);
    int n = 0, n_now = 0;
    DIR *d = opendir("/proc");
    struct dirent *e;
    while (d && (e = readdir(d)) && n < max) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9')
            continue;
        int pid = atoi(e->d_name);
        char path[64], buf[1024];
        snprintf(path, sizeof path, "/proc/%d/stat", pid);
        FILE *f = fopen(path, "r");
        if (!f)
            continue;
        size_t got = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[got] = 0;
        /* "pid (name with anything in it) S ppid … utime stime … rss": the name ends at the LAST ')' */
        char *open = strchr(buf, '('), *close = strrchr(buf, ')');
        if (!open || !close || close < open)
            continue;
        HwProc *pr = &p[n];
        memset(pr, 0, sizeof *pr);
        pr->pid = pid;
        snprintf(pr->name, sizeof pr->name, "%.*s", (int) (close - open - 1), open + 1);
        unsigned long long ut = 0, st = 0;
        long rss = 0;
        /* after ')': state(3) ppid pgrp session tty tpgid flags minflt cminflt majflt cmajflt utime(14) stime(15)
         * cutime cstime priority nice threads itrealvalue starttime vsize rss(24) */
        if (sscanf(close + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu %*d %*d %*d %*d %*d %*d %*u %*u %ld",
                   &ut, &st, &rss) != 3)
            continue;
        pr->rss = (long long) rss * page;
        unsigned long long ticks = ut + st;
        pr->cpu = 0;
        if (!first)
            for (int i = 0; i < n_last; i++)
                if (last[i].pid == pid) {
                    pr->cpu = ticks >= last[i].ticks ? 100.0 * (double) (ticks - last[i].ticks) / (double) hz / dt : 0;
                    break;
                }
        if (n_now < 4096) {
            now_t[n_now].pid = pid;
            now_t[n_now].ticks = ticks;
            n_now++;
        }
        /* whose: the real uid from status */
        snprintf(path, sizeof path, "/proc/%d/status", pid);
        f = fopen(path, "r");
        pr->uid = -1;
        while (f && fgets(buf, sizeof buf, f))
            if (!strncmp(buf, "Uid:", 4)) {
                pr->uid = atoi(buf + 4);
                break;
            }
        if (f)
            fclose(f);
        user_name(pr->uid, pr->user, sizeof pr->user);
        n++;
    }
    if (d)
        closedir(d);
    memcpy(last, now_t, sizeof now_t[0] * (size_t) n_now);
    n_last = n_now;
    last_t = now;
    return n;
}
