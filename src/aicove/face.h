/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The persona's portrait at the top right of the chat, round, with a ring that pulses while the
 * model works (face.c) */
#ifndef AICOVESX_FACE_H
#define AICOVESX_FACE_H
#include "slynx.h"

enum { FACE_QUIET, FACE_THINKING, FACE_WRITING, FACE_LOADING, FACE_PAINTING };

SxWidget *face_new(SxWindow *win, int size);            /* size: pixels at scale 1 */
void face_set(SxWidget *w, const char *picture, const char *name);   /* picture "" or NULL: the letter */
void face_state(SxWidget *w, int state);                /* FACE_*: the ring */
/* ↓ in its corner: an answer is ready further down; a click on it calls on_change */
void face_badge(SxWidget *w, int on);
int face_has_badge(SxWidget *w);
/* a picture cut round, d pixels across (the corners see-through); NULL: not one we read */
SxImage *face_round_image(SxApp *a, const char *path, int d);

#endif
