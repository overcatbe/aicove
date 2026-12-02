/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Graphics cards, from the kernel and the vendor's own tool:
 *
 *   AMD      /sys/class/drm/cardN/device: mem_info_vram_total/used (its own memory),
 *            mem_info_gtt_total/used (system memory it may use: what a big model lives in on an APU),
 *            gpu_busy_percent, the temperature from hwmon
 *   NVIDIA   nvidia-smi --query-gpu (name, memory, load, temperature), and its programs
 *            (--query-compute-apps)
 *   Intel    the name; its memory is the system's
 *   names    lspci -mm for the card's slot
 *   who      /proc/<pid>/fdinfo: every program with the card open says how much of its memory it
 *            holds (drm-total-vram / -gtt, or drm-memory-* on older kernels), once per client;
 *            only your own programs can be read */
#define _GNU_SOURCE
#include "gpu.h"
#include "slynx.h"
#include <ctype.h>
#include <dirent.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static long long read_ll(const char *path)
{
    FILE *f = fopen(path, "r");
    long long v = -1;
    if (f) {
        if (fscanf(f, "%lld", &v) != 1)
            v = -1;
        fclose(f);
    }
    return v;
}

static void pci_name(const char *dev, char *out, size_t n)
{
    *out = 0;
    char p[300], slot[64] = "";
    snprintf(p, sizeof p, "%s/uevent", dev);
    FILE *f = fopen(p, "r");
    if (!f)
        return;
    char l[200];
    while (fgets(l, sizeof l, f))
        if (!strncmp(l, "PCI_SLOT_NAME=", 14)) {
            snprintf(slot, sizeof slot, "%.60s", l + 14);
            slot[strcspn(slot, "\n")] = 0;
        }
    fclose(f);
    if (!*slot)
        return;
    char *argv[] = { "lspci", "-mm", "-s", slot, NULL }, *said = NULL;
    sx_run(argv, NULL, NULL, SX_RUN_QUIET, &said);
    const char *pos = said;
    /* 65:00.0 "Display controller" "Vendor" "Device [Name / Name]" … : the fourth quoted field */
    if (sx_next_line(&pos, l, sizeof l)) {
        char *q = l;
        for (int k = 0; k < 5 && q; k++)
            q = strchr(q + (k ? 1 : 0), '"');
        if (q) {
            char *e = strchr(q + 1, '"');
            if (e) {
                snprintf(out, n, "%.*s", (int) (e - q - 1), q + 1);
                /* "Strix Halo [Radeon Graphics / … / Radeon 8060S Graphics]": the bracket's last name */
                char *br = strchr(out, '['), *last = br ? strrchr(br, '/') : NULL;
                if (br && strchr(br, ']')) {
                    char tmp[200];
                    const char *from = last ? last + 1 : br + 1;
                    while (*from == ' ')
                        from++;
                    snprintf(tmp, sizeof tmp, "%.*s", (int) strcspn(from, "]"), from);
                    snprintf(out, n, "%s", tmp);
                }
            }
        }
    }
    sx_run_free(said);
}

static int nvidia(Gpu *g, int max)
{
    char *argv[] = { "nvidia-smi", "--query-gpu=name,memory.total,memory.used,utilization.gpu,temperature.gpu",
                     "--format=csv,noheader,nounits", NULL }, *said = NULL;
    if (sx_run(argv, NULL, NULL, SX_RUN_QUIET, &said) != 0) {
        sx_run_free(said);
        return 0;
    }
    int n = 0;
    char l[400];
    for (const char *pos = said; n < max && sx_next_line(&pos, l, sizeof l);) {
        Gpu *x = &g[n];
        memset(x, 0, sizeof *x);
        char name[200];
        long long tot, used;
        int busy, temp;
        if (sscanf(l, "%199[^,], %lld, %lld, %d, %d", name, &tot, &used, &busy, &temp) == 5) {
            snprintf(x->name, sizeof x->name, "%s", name);
            snprintf(x->vendor, sizeof x->vendor, "NVIDIA");
            x->vram_total = tot << 20;
            x->vram_used = used << 20;
            x->busy = busy;
            x->temp = temp;
            n++;
        }
    }
    sx_run_free(said);
    return n;
}

/* live: the names (lspci) once per card, then remembered; nvidia-smi at most every 2 s */
static int read_cards(Gpu *g, int max, int live);

int gpu_read(Gpu *g, int max)
{
    return read_cards(g, max, 0);
}

int gpu_live(Gpu *g, int max)
{
    return read_cards(g, max, 1);
}

static int nvidia_live(Gpu *g, int max)
{
    static Gpu cache[GPU_MAX];
    static int n_cache;
    static struct timespec last;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (!last.tv_sec || now.tv_sec - last.tv_sec >= 2) {
        n_cache = nvidia(cache, GPU_MAX);
        last = now;
    }
    int n = n_cache < max ? n_cache : max;
    memcpy(g, cache, sizeof g[0] * (size_t) n);
    return n;
}

static int read_cards(Gpu *g, int max, int live)
{
    static char names[GPU_MAX * 2][200], name_of[GPU_MAX * 2][300];
    static int n_names;
    int n = 0, have_nvidia = 0;
    glob_t gl;
    if (glob("/sys/class/drm/card[0-9]*/device", 0, NULL, &gl) == 0) {
        for (size_t i = 0; i < gl.gl_pathc && n < max; i++) {
            const char *d = gl.gl_pathv[i];
            if (strstr(d, "-"))
                continue;                   /* card0-eDP-1: a connector, not a card */
            char p[300];
            snprintf(p, sizeof p, "%s/vendor", d);
            long long vendor = -1;
            FILE *f = fopen(p, "r");
            if (f) {
                if (fscanf(f, "%llx", &vendor) != 1)
                    vendor = -1;
                fclose(f);
            }
            if (vendor == 0x10de) {
                have_nvidia = 1;            /* nvidia-smi says more */
                continue;
            }
            if (vendor != 0x1002 && vendor != 0x8086)
                continue;
            Gpu *x = &g[n];
            memset(x, 0, sizeof *x);
            snprintf(x->vendor, sizeof x->vendor, vendor == 0x1002 ? "AMD" : "Intel");
            int known = -1;                 /* live: the name looked up once */
            for (int k = 0; live && k < n_names; k++)
                if (!strcmp(name_of[k], d))
                    known = k;
            if (known >= 0) {
                snprintf(x->name, sizeof x->name, "%s", names[known]);
            } else {
                pci_name(d, x->name, sizeof x->name);
                if (live && n_names < GPU_MAX * 2) {
                    snprintf(names[n_names], sizeof names[0], "%s", x->name);
                    snprintf(name_of[n_names], sizeof name_of[0], "%s", d);
                    n_names++;
                }
            }
            if (!*x->name)
                snprintf(x->name, sizeof x->name, _("%s graphics"), x->vendor);
            snprintf(p, sizeof p, "%s/mem_info_vram_total", d);
            x->vram_total = read_ll(p) > 0 ? read_ll(p) : 0;
            snprintf(p, sizeof p, "%s/mem_info_vram_used", d);
            x->vram_used = read_ll(p) > 0 ? read_ll(p) : 0;
            snprintf(p, sizeof p, "%s/mem_info_gtt_total", d);
            x->gtt_total = read_ll(p) > 0 ? read_ll(p) : 0;
            snprintf(p, sizeof p, "%s/mem_info_gtt_used", d);
            x->gtt_used = read_ll(p) > 0 ? read_ll(p) : 0;
            snprintf(p, sizeof p, "%s/gpu_busy_percent", d);
            long long b = read_ll(p);
            x->busy = b >= 0 ? (int) b : -1;
            x->temp = -1;
            char pat[320];
            snprintf(pat, sizeof pat, "%s/hwmon/hwmon*/temp1_input", d);
            glob_t th;
            if (glob(pat, 0, NULL, &th) == 0) {
                long long t = read_ll(th.gl_pathv[0]);
                if (t > 0)
                    x->temp = (int) (t / 1000);
                globfree(&th);
            }
            n++;
        }
        globfree(&gl);
    }
    if (have_nvidia && n < max)
        n += live ? nvidia_live(g + n, max - n) : nvidia(g + n, max - n);
    return n;
}

/* ---- who holds how much ---- */
static int by_size(const void *a, const void *b)
{
    const GpuUser *x = a, *y = b;
    long long sx = x->vram + x->gtt, sy = y->vram + y->gtt;
    return sx < sy ? 1 : sx > sy ? -1 : 0;
}

/* "12300 KiB" → bytes */
static long long amount(const char *v)
{
    long long n = atoll(v);
    if (strstr(v, "GiB"))
        return n << 30;
    if (strstr(v, "MiB"))
        return n << 20;
    if (strstr(v, "KiB"))
        return n << 10;
    return n;
}

int gpu_users(GpuUser *u, int max)
{
    int n = 0;
    DIR *d = opendir("/proc");
    if (!d)
        return 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < max) {
        if (!isdigit((unsigned char) e->d_name[0]))
            continue;
        char fdi[300];
        snprintf(fdi, sizeof fdi, "/proc/%s/fdinfo", e->d_name);
        DIR *fd = opendir(fdi);
        if (!fd)
            continue;
        long long vram = 0, gtt = 0;
        long long clients[64];
        int nc = 0;
        struct dirent *g;
        while ((g = readdir(fd))) {
            if (g->d_name[0] == '.')
                continue;
            char p[600];
            snprintf(p, sizeof p, "%s/%s", fdi, g->d_name);
            FILE *f = fopen(p, "r");
            if (!f)
                continue;
            char l[200];
            long long client = -1, v = 0, t = 0;
            int has_total = 0;
            while (fgets(l, sizeof l, f)) {
                if (!strncmp(l, "drm-client-id:", 14))
                    client = atoll(l + 14);
                else if (!strncmp(l, "drm-total-vram:", 15))
                    v = amount(l + 15), has_total = 1;
                else if (!strncmp(l, "drm-total-gtt:", 14))
                    t = amount(l + 14), has_total = 1;
                else if (!has_total && !strncmp(l, "drm-memory-vram:", 16))
                    v = amount(l + 16);
                else if (!has_total && !strncmp(l, "drm-memory-gtt:", 15))
                    t = amount(l + 15);
            }
            fclose(f);
            if (client < 0)
                continue;
            int seen = 0;                   /* the same client open twice counts once */
            for (int k = 0; k < nc; k++)
                seen |= clients[k] == client;
            if (seen || nc >= 64)
                continue;
            clients[nc++] = client;
            vram += v;
            gtt += t;
        }
        closedir(fd);
        if (vram + gtt <= 0)
            continue;
        GpuUser *x = &u[n++];
        x->pid = (pid_t) atoi(e->d_name);
        x->vram = vram;
        x->gtt = gtt;
        char p[300];
        snprintf(p, sizeof p, "/proc/%s/comm", e->d_name);
        FILE *f = fopen(p, "r");
        x->comm[0] = 0;
        if (f) {
            if (fgets(x->comm, sizeof x->comm, f))
                x->comm[strcspn(x->comm, "\n")] = 0;
            fclose(f);
        }
    }
    closedir(d);
    qsort(u, (size_t) n, sizeof *u, by_size);
    return n;
}
