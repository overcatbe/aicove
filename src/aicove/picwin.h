/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A picture's own window: how it was made, changed, made again (picwin.c) */
#ifndef AICOVESX_PICWIN_H
#define AICOVESX_PICWIN_H
#include "slynx.h"

/* dir: the persona's folder, picture: its name in it ("pictures/…"), lora: the persona's own;
 * made(dir, new picture, NULL, data) for a picture made again, made(dir, NULL, why, data) when it
 * failed; busy(1) when it starts, busy(0) when it's done. The window closes on Again. */
void picwin_open(const char *dir, const char *lora, const char *picture,
                 void (*made)(const char *dir, const char *picture, const char *why, void *data),
                 void (*busy)(int on), void *data);

#endif
