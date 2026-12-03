/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A persona's knowledge in a window of its own (knowwin.c) */
#ifndef AICOVE_KNOWWIN_H
#define AICOVE_KNOWWIN_H
#include "persona.h"

/* opens it (or brings it to the front, showing p's); chooser: the program that picks a file
 * (it's run as "<chooser> --choose file START") */
void knowledge_window(SxApp *app, const Persona *p, const char *chooser);

#endif
