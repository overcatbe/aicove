/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A persona's machines (persona.txt "machines: here, box"): looking at them runs by itself, a
 * command runs only after your yes (machines.c) */
#ifndef AICOVE_MACHINES_H
#define AICOVE_MACHINES_H
#include "persona.h"

/* the tools for these machines (with_run: machine_run too; jobs: not, nobody to say yes); NULL none */
SxJson *machines_tools(const char *machines, int with_run);
int machines_is_tool(const char *name);
int machines_is_run(const char *name);          /* machine_run: asks you first */
char *machines_describe(const char *name, const char *arguments);      /* one line for the chat (malloc'd) */

typedef void (*MachinesDone)(char *result, void *data);                 /* result malloc'd: the caller frees it */
/* a looking one, in the background: done once */
void machines_look(SxApp *app, const Persona *p, const char *name, const char *arguments, MachinesDone done,
                   void *data);
char *machines_look_now(const Persona *p, const char *name, const char *arguments);   /* waiting (jobs) */

/* a command: checked and made ready (then ask with title and message, both malloc'd, and give your
 * answer to machines_go), or not (NULL; *answer is what the model gets, malloc'd) */
typedef struct MachinesRun MachinesRun;
MachinesRun *machines_prepare(const Persona *p, const char *arguments, char **answer, char **title, char **message);
void machines_go(SxApp *app, MachinesRun *r, int yes, MachinesDone done, void *data);  /* frees r */
char *machines_refuse(const Persona *p, const char *arguments);         /* a job's: nobody to ask (malloc'd) */

void machines_stop(void);                       /* Stop: what runs on a machine now ends */

/* AIcove's own key for this (~/.ssh/aicove_machines_ed25519, apart from the tunnels' keys; no passphrase: it works unattended; one for every
 * persona). Its line for a machine's ~/.ssh/authorized_keys ("restrict,pty ssh-ed25519 … aicove-machines@host":
 * no forwarding of any kind, a terminal only); 0 no key yet */
int machines_key_line(char *out, size_t n);
int machines_key_make(char *why, size_t n);     /* 0 made (or there already); else why not */

#endif
