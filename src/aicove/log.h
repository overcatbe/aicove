/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The strip at the bottom of AIcove's window: what's happening, a few lines like a terminal
 * (log.c) */
#ifndef AICOVESX_LOG_H
#define AICOVESX_LOG_H
#include "slynx.h"

SxWidget *log_new(SxWindow *win, int rows);
void log_add(SxWidget *w, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int log_height(SxWidget *w);                    /* pixels for its rows */
int log_row_height(SxWidget *w);                /* one row */
void log_set_rows(SxWidget *w, int rows);       /* as many rows (at least 1) */
/* follow a file (llama-server's log): its new lines come in as it grows; checked once a second */
void log_follow(SxWidget *w, const char *path);
void log_restart(SxWidget *w);                  /* the file begins anew (a model was started): from its start */

#endif
