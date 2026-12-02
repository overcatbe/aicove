/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* What other windows (Writing) use of the chat window's state (main.c) */
#ifndef AICOVESX_APP_H
#define AICOVESX_APP_H
#include "persona.h"

const char *app_running(void);          /* the model that answers (llama-server's id), "" none */
int app_starting(void);                 /* a model is being started */
int app_n_ctx(void);                    /* its context in tokens (0 unknown) */
char *app_persona_text(const Persona *p);       /* its prompt and memories, malloc'd */
void app_style(SxJson *req, int style);         /* 1 Factual, 2 Creative, 3 Story (0 none) */
/* a request's settings as the chat's: the persona's, the never-list, a style, thinking on or off */
void app_controls(SxJson *req, const Persona *p, int style, int think);
/* the persona's own model started (else the one chosen in the chat window); 0 it starts, -1 and why */
int app_start_for(const Persona *p, char *why, size_t n);

#endif
