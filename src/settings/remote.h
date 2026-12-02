/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Other machines' models and AI helpers (remote.c), as AIcove did it: the other machine runs slynx
 * too and answers over ssh (slynxsys --ai info|start|stop); what it has is kept here and shown
 * beside the local ones; started there when needed, a tunnel brings it to the same port here. */
#ifndef SYS_REMOTE_H
#define SYS_REMOTE_H
#include <stddef.h>
#include <sys/types.h>

#define REMOTE_MAX 48
enum { RK_MODEL, RK_PICTURES, RK_VOICE, RK_SEARCH };

typedef struct {
    char host[64];                  /* the machine (a name from ~/.ssh/config) */
    char id[96];                    /* its name there */
    char name[128];                 /* shown */
    int kind;                       /* RK_* */
    int eyes, present, port;
} RemoteItem;

/* ---- the machine asked (slynxsys --ai …) ---- */
char *remote_info_json(void);                               /* what this machine has, malloc'd */
int remote_local_start(const char *id, int idle, char *msg, int len);   /* 1 started */
int remote_local_stop(const char *id, char *msg, int len);

/* ---- the asking machine ---- */
int remote_machines(char (*hosts)[64], int max);            /* ai machines = box, laptop, … */
/* ask host (ssh, at most a few seconds); its items into items, kept for remote_known; how many,
 * -1 unavailable */
int remote_ask(const char *host, RemoteItem *items, int max);
int remote_known(RemoteItem *items, int max);               /* every machine's, as last asked */
/* asking in the background: ssh's arguments (buf holds the command there), then its answer kept */
void remote_ask_argv(const char *host, char *argv[8], char *buf, size_t n);
int remote_store(const char *host, int code, const char *out);     /* 1: it answered */
int remote_available(const char *host);                     /* it answered the last time it was asked */
/* started there, the tunnel here on its port (whatever runs on that port here stopped first); 1 done */
int remote_start(const RemoteItem *it, char *msg, int len);
int remote_stop_port(int port, char *msg, int len);         /* the tunnel on that port and its server there */
/* the tunnel on that port: whose (host, id into them); its pid, 0 none */
pid_t remote_tunnel(int port, char *host, size_t hn, char *id, size_t in);

#endif
