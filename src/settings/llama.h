/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* slynx's language models: their settings files and llama-server, started and stopped (llama.c) */
#ifndef SYS_LLAMA_H
#define SYS_LLAMA_H
#include <stddef.h>
#include <sys/types.h>

#define LLAMA_PORT 8080             /* where chat programs find it: 127.0.0.1 only */

typedef struct {
    char id[96];                    /* its file's name without .txt */
    char name[128], desc[300], model[300], eyes[300], host[64], layers[32], options[1200];
    int present;                    /* its model file is there */
} Launcher;

void llama_models_dir(char *out, size_t n);     /* the models folder (the setting, else found, else ~/models) */
void llama_server_path(char *out, size_t n);    /* llama-server (the setting, else PATH, else found); "" none */
/* nothing set: found by looking where they usually are; 1 found */
int llama_found_server(char *out, size_t n);
int llama_found_models_dir(char *out, size_t n);
void llama_launchers_dir(char *out, size_t n);  /* ~/.config/slynx/models */
void llama_launcher_path(const char *id, char *out, size_t n);
void llama_file(const char *f, char *out, size_t n);   /* a model or eyes file: relative ones in the models folder */
int llama_launchers_load(Launcher *l, int max); /* this machine's first, by name */
pid_t llama_running(char *model, size_t n);     /* a llama-server of yours: its pid and model file; 0 none */
/* started on its own (no shell), its output into ~/.cache/slynx/llama-server.log; 1 started, else msg */
int llama_start(const Launcher *l, char *msg, int len);
int llama_start_file(const char *path, char *msg, int len);
int llama_stop(char *msg, int len);             /* 1 stopped (or nothing ran) */
int llama_stop_wait(char *msg, int len);        /* the same, and back when it's gone (10 s at most) */
/* the idle stop: a model nobody used for llama_idle_minutes (0: never) is stopped by a watcher
 * started with it; everything that uses the model calls llama_used */
void llama_used(void);
int llama_idle_minutes(void);
extern int llama_idle_watch;                    /* 0: the next start gets no idle stop here */

#endif
