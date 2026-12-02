/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* What the machine is made of, and how it's doing (sysinfo.c), shared by slynxsys (Hardware, Sensors, Monitor) and slynxcontrol: no root, no inxi. */
#ifndef SYS_HW_H
#define SYS_HW_H

#define HW_DISKS 16
#define HW_MOUNTS 24
#define HW_SENSORS 48

typedef struct {
    char vendor[64], product[128], board[64], bios[64], bios_date[32];
    char os[128], kernel[64];
    long uptime;                    /* seconds */
    char cpu[160];
    int threads, cores, mhz_now, mhz_max, load;     /* load: percent since the last call; -1 the first time */
    long long mem_total, mem_avail, swap_total, swap_free;     /* bytes */
} HwInfo;

typedef struct {
    char name[32], model[96];
    long long size;                 /* bytes */
    int ssd;
} HwDisk;

typedef struct {
    char dev[64], dir[128], type[16];
    long long size, free;
} HwMount;

typedef struct {
    char chip[48], label[48];       /* "k10temp", "Tctl" */
    int value;                      /* °C or RPM */
    int fan;                        /* 1: a fan (RPM) */
    int hw;                         /* which hwmon it came from: two disks both called "nvme" stay apart */
    int high, crit;                 /* the chip's own limits, °C (temp*_max, temp*_crit); a fan's highest
                                     * RPM in high (fan*_max); 0: it doesn't say */
} HwSensor;

void hw_read(HwInfo *h);
int hw_disks(HwDisk *d, int max);
int hw_mounts(HwMount *m, int max);
int hw_sensors(HwSensor *s, int max);

/* ---- live, light: what a monitor reads every second or two (slynxsys → Monitor, slynxcontrol) ----
 * Only /proc and /sys, nothing started. The rates (CPU, network) are since the caller's last call,
 * so each program keeps its own: the first call gives -1 for them. */
#define HW_CORES 256
typedef struct {
    int cpu;                        /* percent, all of them together; -1 the first time */
    int cores, core[HW_CORES];      /* each one, percent */
    long long mem_total, mem_avail, swap_total, swap_free;     /* bytes */
    long long net_rx, net_tx;       /* bytes a second, every interface but lo; -1 the first time */
    int hottest;                    /* °C, the hottest temperature any sensor shows; -1: none */
    char hottest_name[96];          /* "k10temp Tctl" */
    long long root_size, root_free; /* the disk / is on, bytes */
} HwLive;
void hw_live(HwLive *l);

/* the running processes: name, whose, how busy (since the last call), memory */
typedef struct {
    int pid;
    char name[64], user[32];
    int uid;
    double cpu;                     /* percent of one core since the last call (can pass 100 on many) */
    long long rss;                  /* bytes in memory */
} HwProc;
int hw_procs(HwProc *p, int max);   /* how many; unsorted */

#endif
