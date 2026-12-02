/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Graphics cards: their memory, how busy, how warm, and who uses the memory (gpu.c), shared by
 * slynxsys (Hardware, Monitor) and slynxcontrol. */
#ifndef SX_GPU_H
#define SX_GPU_H

#include <sys/types.h>

#define GPU_MAX 4
#define GPU_USERS 32

typedef struct {
    char name[200];
    char vendor[16];                /* AMD, NVIDIA, Intel */
    long long vram_total, vram_used;    /* bytes; total 0: not told */
    long long gtt_total, gtt_used;      /* shared memory (AMD's GTT) */
    int busy, temp;                 /* percent, °C; -1 not told */
} Gpu;

typedef struct {
    pid_t pid;
    char comm[32];
    long long vram, gtt;            /* bytes */
} GpuUser;

int gpu_read(Gpu *g, int max);
int gpu_live(Gpu *g, int max);      /* the same, light: names remembered, nvidia-smi at most every 2 s */
int gpu_users(GpuUser *u, int max);  /* the biggest first; only programs of yours can be seen */

#endif
