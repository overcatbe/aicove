/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The tools a chat or a job may let the model use (aitools.c): the web, pictures */
#ifndef AICOVESX_AITOOLS_H
#define AICOVESX_AITOOLS_H
#include "slynx.h"

/* the tools' descriptions for llama-server (TOOL_* bits from history.h); NULL: none */
SxJson *aitools_defs(int tools);
/* one call, in the background: done(result, note, picture) once (result malloc'd, the caller frees
 * it; note: what it did, "searching: …"; picture: a picture it made, "pictures/…" in dir, or NULL).
 * dir: the persona's folder */
void aitools_run(SxApp *app, const char *dir, const char *lora, const char *name, const char *args,
                 void (*done)(char *result, const char *note, const char *picture, void *data), void *data);
/* the same, waiting (no window: jobs); a picture's name into picture ("" none) */
char *aitools_run_now(const char *dir, const char *lora, const char *name, const char *args, char *picture, size_t pn);
/* a picture again with its settings (the picture window): seed 0 a new one, lora "" none */
void aitools_picture(SxApp *app, const char *dir, const char *desc, const char *shape, long seed, const char *lora,
                     int facefix, void (*done)(char *result, const char *note, const char *picture, void *data),
                     void *data);
/* how a picture was made (pictures/<name>.txt beside it); 0: not known */
int aitools_picture_info(const char *dir, const char *picture, char *desc, size_t dn, char *shape, size_t sn,
                         long *seed, char *lora, size_t ln);

#endif
