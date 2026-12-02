/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A story's memory (its bible), as AIcove's writing.py keeps it (memory.c): an archivist's note per
 * chapter, the cast and the threads made from them, your style and plans; what you edit is locked. */
#ifndef AICOVESX_MEMORY_H
#define AICOVESX_MEMORY_H
#include "writing.h"

enum { MEM_NONE, MEM_OK, MEM_OUTDATED, MEM_LOCKED };
#define MEM_PAGES 4
extern const char *const MEM_PAGE_FILES[MEM_PAGES];     /* style.md cast.md threads.md plans.md */
extern const char *const MEM_PAGE_NAMES[MEM_PAGES];     /* N_("Style (yours)") … */

int mem_state(const WrProject *p, const char *file, const char *chapter_text);    /* MEM_* */
int mem_any(const WrProject *p);                        /* any chapter note there */
char *mem_read(const WrProject *p, const char *name);   /* "chapters/c001.md" or "cast.md": its text ("" none) */
/* as you saved it: what differs from the model's version is locked (a note whole, a page's sections) */
void mem_save_by_user(const WrProject *p, const char *name, const char *text);
void mem_unlock(const WrProject *p, const char *name);  /* a note: read again next time; a page: its sections free */
/* the memory for a request about open_file, in about room characters ("" none; malloc'd) */
char *mem_for_prompt(const WrProject *p, const char *open_file, size_t room, const char *about);

/* reading: a note for each of files (none yet, or the chapter changed; again: also those up to date;
 * never locked ones); pages: 1 the cast and threads brought up to date with each note, 2 made again
 * from all notes at the end */
typedef struct {
    void (*progress)(const char *text, void *data);
    void (*noted)(const char *file, void *data);        /* a note written */
    void (*done)(const char *error, void *data);        /* the end (error NULL: fine, or stopped) */
    void *data;
} MemCalls;
int mem_build(SxApp *app, const WrProject *p, char *const *files, int n, int pages, int again, const MemCalls *calls);
void mem_stop(void);
int mem_busy(void);

#endif
