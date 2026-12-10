/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* File tools for personas with "files: read" or "files: write", as AIcove's files.py (files.c) */
#ifndef AICOVESX_FILES_H
#define AICOVESX_FILES_H
#include "persona.h"

extern const char FILES_HINT[];     /* goes into the system prompt when it has the tools */

SxJson *files_tools(const char *files);         /* its tools for "read" / "write" (NULL: none) */
int files_is_tool(const char *name);
int files_is_write(const char *name);           /* write_file, edit_file: asks you first */
char *files_run(const Persona *p, const char *name, const char *arguments);   /* a reading one; malloc'd */
char *files_describe(const char *name, const char *arguments);                /* one line for the chat */
/* a path on another machine (or one given to a command): why it's off limits there, NULL fine. The
 * never-list as here, wherever a home folder is, plus VPN keys (*.ovpn, /etc/openvpn, /etc/wireguard) */
const char *files_never_anywhere(const char *path);

/* a write: checked and made ready, or not (then *answer is what the model gets, malloc'd). Ready:
 * ask you with title and message (malloc'd), then files_commit with your answer */
typedef struct FilesWrite FilesWrite;
FilesWrite *files_prepare(const Persona *p, const char *name, const char *arguments, char **answer,
                          char **title, char **message);
char *files_commit(FilesWrite *w, int yes);     /* frees w; what the model gets (malloc'd) */

/* where they may read and write: ~/AIcove/access.txt, one "read: ~/Documents" a line */
typedef struct {
    char read[2048], write[2048], never[2048];  /* a line each */
    int system;
} FilesAccess;
void files_access_load(FilesAccess *a);
int files_access_save(const FilesAccess *a);    /* 0 done */
void files_access_path(char *out, size_t n);

#endif
