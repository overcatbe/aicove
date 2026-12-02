/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A persona's knowledge, as AIcove's knowledge.py: its files, in the prompt or looked up (knowledge.c) */
#ifndef AICOVESX_KNOWLEDGE_H
#define AICOVESX_KNOWLEDGE_H
#include "persona.h"

void knowledge_dir(const Persona *p, char *out, size_t n);     /* <persona>/knowledge */
/* how many files with text, about how many tokens they are */
int knowledge_count(const Persona *p, long *tokens);
/* text for the system prompt ("" none, malloc'd); *look_up: the tools are needed (too big for it) */
char *knowledge_for_prompt(const Persona *p, int n_ctx, int tools_possible, int *look_up);
SxJson *knowledge_tools(void);                  /* search_knowledge, read_knowledge (a new array) */
int knowledge_is_tool(const char *name);
char *knowledge_run(const Persona *p, const char *name, const char *arguments);    /* malloc'd */
char *knowledge_describe(const char *name, const char *arguments);                 /* malloc'd */

#endif
