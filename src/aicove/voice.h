/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Answers read aloud by the voice server (voice.c) */
#ifndef AICOVESX_VOICE_H
#define AICOVESX_VOICE_H
#include "slynx.h"

int voice_available(void);                      /* a voice server among slynxsys's tools */
int voice_profiles(char (*names)[96], int max); /* its saved voices (folder names), sorted; how many */
/* the sound of this text in this voice if it was made before (out: its file) */
int voice_said(const char *dir, const char *profile, const char *text, char *out, size_t n);
/* the sound made (or the one made before): done(file, NULL) or done(NULL, why); dir: the persona's */
void voice_say(SxApp *app, const char *dir, const char *profile, const char *text,
               void (*done)(const char *file, const char *why, void *data), void *data);
int voice_play(SxApp *app, const char *file, void (*end)(void *data), void *data);   /* 0: no player */
void voice_stop(void);
int voice_playing(void);

#endif
