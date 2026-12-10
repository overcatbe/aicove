/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Talking instead of typing: hold to record, let go, the words come back (listen.c) */
#ifndef AICOVESX_LISTEN_H
#define AICOVESX_LISTEN_H
#include "slynx.h"

/* the words heard (text, error NULL), or why not (text NULL, error) */
typedef void (*ListenDone)(const char *text, const char *error, void *data);

/* pressed: recording starts (and the speech server, when it isn't running); 0: it can't (msg says) */
int listen_begin(SxApp *app, ListenDone done, void *data, char *msg, int len);
void listen_end(void);              /* let go: the recording goes to the server, done comes later */
int listen_busy(void);              /* recording, or waiting for the words */

#endif
