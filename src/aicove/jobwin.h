/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The jobs' windows (jobwin.c): every persona's jobs (the agent in the top bar), one persona's
 * jobs (its clock), a job's own window to write it */
#ifndef AICOVESX_JOBWIN_H
#define AICOVESX_JOBWIN_H
#include "persona.h"

/* result(persona id, chat file): a job's last result chosen, to open in the main window */
void jobs_all_window(SxApp *app, void (*result)(const char *id, const char *file));
void jobs_persona_window(SxApp *app, const Persona *p, void (*result)(const char *id, const char *file));

#endif
