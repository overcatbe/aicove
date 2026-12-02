/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The Writing window's Memory tab and its story pages window (memwin.c) */
#ifndef AICOVESX_MEMWIN_H
#define AICOVESX_MEMWIN_H
#include "writing.h"

typedef struct {
    WrProject *(*project)(void);
    const char *(*file)(void);          /* the chapter open ("" none) */
    char *(*text)(void);                /* its text as its file has it */
    void (*save)(void);                 /* what was typed into its file first */
    void (*status)(const char *text);
    void (*relabel)(void);              /* the chapter list's marks (· not in memory) again */
} MemHost;

void memtab_init(SxApp *app, SxWindow *win, const MemHost *host);
void memtab_place(int x, int y, int w, int h);
void memtab_show(int on);
void memtab_chapter_changed(void);      /* the open chapter's note shown */
void memtab_close(void);                /* reading stops; its window closes */

#endif
