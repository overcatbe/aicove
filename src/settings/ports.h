/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* What listens on this machine (ports.c). */
#ifndef SYS_PORTS_H
#define SYS_PORTS_H

enum { REACH_LOCAL, REACH_ADDR, REACH_ALL };   /* this machine only, one address, every network */

typedef struct {
    int port, tcp, six, reach, uid;
    unsigned long inode;
    char addr[48];                  /* the address it listens on (one address only) */
    char user[32];                  /* its owner */
    char program[64];               /* the program, when we may see it ("" root's, another user's) */
    char known[32];                 /* what the port is known for (/etc/services): "ssh", "ipp" */
} Port;

int ports_read(Port *out, int max);         /* every network first, then by port */

#endif
