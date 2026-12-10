/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Other machines' models and AI helpers (remote.c), as AIcove did it: the other machine runs slynx
 * too and answers over ssh (slynxsys --ai info|start|stop); what it has is kept here and shown
 * beside the local ones; started there when needed, a tunnel brings it to the same port here. */
#ifndef SYS_REMOTE_H
#define SYS_REMOTE_H
#include <stddef.h>
#include <sys/types.h>
#include "slynx.h"
#include "tools.h"

#define REMOTE_MAX 48
enum { RK_MODEL, RK_PICTURES, RK_VOICE, RK_SEARCH, RK_LISTEN, RK_KINDS };

typedef struct {
    char host[64];                  /* the machine (a name from ~/.ssh/config) */
    char id[96];                    /* its name there */
    char name[128];                 /* shown */
    int kind;                       /* RK_* */
    int eyes, present, port;
    int fixed;                      /* a server that runs there by itself (no AIcove or slynx to start it):
                                     * used through the tunnel, never started or stopped from here */
    char serve[128];                /* the model name such a server wants in a request ("" none needed) */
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
int remote_known(RemoteItem *items, int max);
int remote_known_host(const char *host, RemoteItem *items, int max);   /* one machine's (in use or not) */               /* every machine's, as last asked */
/* asking in the background: ssh's arguments (buf holds the command there), then its answer kept */
void remote_ask_argv(const char *host, char *argv[8], char *buf, size_t n);
int remote_store(const char *host, int code, const char *out);     /* 1: it answered */
int remote_available(const char *host);                     /* it answered the last time it was asked */
/* started there, the tunnel here on its port (whatever runs on that port here stopped first); 1 done */
int remote_start(const RemoteItem *it, char *msg, int len);
int remote_stop_port(int port, char *msg, int len);         /* the tunnel on that port and its server there */
/* the tunnel on that port: whose (host, id into them); its pid, 0 none */
pid_t remote_tunnel(int port, char *host, size_t hn, char *id, size_t in);

/* ---- the Machines tab ---- */
typedef struct {
    char name[64];                  /* Host in ~/.ssh/config */
    char address[128], user[64];    /* its HostName and User ("" not said) */
} SshHost;
int remote_ssh_hosts(SshHost *h, int max);                  /* every Host in ~/.ssh/config (and its Includes) */
int remote_use(SxApp *app, const char *host, int on);       /* into ai "machines" or out of it; 1 saved */
int remote_asked(const char *host);                         /* asked at least once (its answer is kept) */
int remote_why(const char *host, char *out, size_t n);      /* why it didn't answer the last time; 0 it did */
int remote_problems(const char *host, char (*out)[300], int max);   /* what it says keeps its models from running */
/* the first helper of that kind on a machine that answered (the one whose tunnel runs first), as one of
 * our tools: its address the tunnel's, its remote the machine; 0 none */
int remote_helper_tool(const char *const *prefixes, Tool *out);
int remote_helper_tool_on(const char *const *prefixes, const char *host, Tool *out);   /* that machine's only */
int remote_helper_hosts(const char *const *prefixes, char (*hosts)[64], int max);   /* the machines that have one */
void remote_tool_used(const Tool *t);                       /* another machine's helper was used (its idle stop) */
int remote_find(const char *host, const char *id, RemoteItem *out);  /* one machine's item, as last asked */
int remote_runs(const RemoteItem *it);
/* the model name the server behind this machine's model tunnel wants in a request ("" none: llama-server
 * here, or one AIcove started there); 1 a tunnel runs */
int remote_served_model(char *out, size_t n);                      /* its tunnel runs here */
int remote_local_port(const RemoteItem *it);                /* where it's reached here (a helper: a port of its own) */
void remote_used(int local);                                /* it was used now: its idle stop counts from here */

#endif
