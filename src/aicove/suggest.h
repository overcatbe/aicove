/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Changes a model suggests in a chapter, as AIcove's writing.py has them (suggest.c): word by word
 * against the old text, kept until taken or declined in writing/<id>/suggestions/c001.json. */
#ifndef AICOVESX_SUGGEST_H
#define AICOVESX_SUGGEST_H
#include "writing.h"

typedef struct {
    size_t at;                      /* where old starts in the chapter file's text (bytes here) */
    char *old, *new_;               /* malloc'd */
    char by[128];
    double time;
} Sug;

/* old (starting at at in the chapter) against new, word by word: one change per difference, those
 * close together as one; how many (*out malloc'd) */
int sug_diff(const char *old, const char *new_, size_t at, const char *by, Sug **out);
char *sug_typography(const char *old, const char *new_);     /* new written old's way (malloc'd) */
/* where text's passage is that new is a version of (start, end in bytes), 0 none */
int sug_matching(const char *text, const char *new_, size_t *start, size_t *end);
/* where s->old is in text now: its place, else the nearest one (-1 not there) */
long sug_locate(const char *text, const Sug *s);
int sug_load(const WrProject *p, const char *file, const char *text, Sug **out);    /* how many */
int sug_save(const WrProject *p, const char *file, const char *text, const Sug *s, int n);
void sug_free(Sug *s, int n);
/* a <rewrite> block's text in an answer (malloc'd, NULL none); the answer with it as a note */
char *sug_rewrite_in(const char *answer);
char *sug_without_rewrite(const char *answer, const char *note);
/* the chapter cut into passages of about 600 words at paragraph ends, the title line left out:
 * starts and lengths (malloc'd); how many */
int sug_parts(const char *text, size_t from, size_t to, size_t **starts, size_t **lens);

#endif
