/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A story as one file, as AIcove's writing.py exports it: Markdown, plain text, HTML, EPUB, Word
 * (export.c). PDF is left out for now. */
#ifndef AICOVESX_EXPORT_H
#define AICOVESX_EXPORT_H
#include "writing.h"

#define EX_KINDS 5
extern const char *const EX_NAMES[EX_KINDS];   /* "Markdown", … (N_) */
extern const char *const EX_ENDS[EX_KINDS];    /* ".md", … */

/* the story's chapters into path as kind (0 … EX_KINDS-1); only_done: those marked done.
 * How many chapters went in (0: none to export), -1 and why */
int ex_export(const WrProject *p, int kind, const char *path, const char *author, int only_done, char *why,
              size_t n);
/* a chapter's body as the HTML a site like AO3 takes (no title), malloc'd */
char *ex_for_posting(const char *body);
/* Markdown (one paragraph a line) as HTML, as Python-Markdown makes it, malloc'd */
char *ex_md_html(const char *body);

#endif
