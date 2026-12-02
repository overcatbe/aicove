/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Writing, as AIcove's writing.py: long texts as projects of chapters, one Markdown file each
 * (writing.c). Same files as AIcove's, so a project folder can be copied over by hand. */
#ifndef AICOVESX_WRITING_H
#define AICOVESX_WRITING_H
#include "slynx.h"

#define WR_MAX_CHAPTERS 2000
extern const char *const WR_SPLITS[4];          /* how Import cuts a text into chapters */

typedef struct {
    char file[16];                  /* c001.md */
    int done;                       /* status: done (else draft) */
} WrChapter;

typedef struct {
    char id[128], title[256], author[256], persona[128], memory_model[128], paragraphs[16];
    int git;
    WrChapter *ch;
    int n;
    char *cast;                     /* its "cast:" lines as they were (kept, not used yet) */
} WrProject;

void wr_dir(char *out, size_t n);                           /* ~/AIcove/writing */
void wr_folder(const char *id, char *out, size_t n);         /* …/<id> */
int wr_load_all(WrProject **out);                           /* by title; how many */
int wr_read(const char *id, WrProject *p);                   /* 0 done */
int wr_write(const WrProject *p);                            /* project.txt; 0 done */
void wr_free(WrProject *p);
void wr_free_all(WrProject *p, int n);

char *wr_chapter(const WrProject *p, const char *file);      /* its text ("" none), malloc'd */
int wr_save_chapter(const WrProject *p, const char *file, const char *text);
/* a new chapter after the one in file after (NULL: at the end): its file into out; 0 done */
int wr_add_chapter(WrProject *p, const char *title, const char *body, const char *after, char *out, size_t n);
int wr_delete_chapter(WrProject *p, const char *file);       /* into the project's .trash */
void wr_move_chapter(WrProject *p, const char *file, int step);
void wr_set_status(WrProject *p, const char *file, int done);
/* with git on: one commit of whatever changed; "" or what went wrong (malloc'd) */
char *wr_commit(const WrProject *p, const char *message);
/* a new project with these chapters (titles[i], bodies[i]); its id into id; 0 done */
int wr_create(const char *title, int n, char *const *titles, char *const *bodies, int git, char *id, size_t idn);
int wr_trash(const char *id);                                /* the whole project into writing/.trash */
int wr_to_lines(WrProject *p);
char *wr_lines(const char *text);                            /* one line per paragraph, malloc'd */                               /* an old project: one line per paragraph */

int wr_words(const char *text);
void wr_title_of(const char *text, const char *fallback, char *out, size_t n);
const char *wr_body_of(const char *text);                    /* without its title line (points into text) */

/* import: a file's text as Markdown (malloc'd), NULL and why */
char *wr_read_file(const char *path, char *why, size_t n);
/* text cut into pieces: titles, bodies (malloc'd arrays of malloc'd strings), is_chapter; how many */
int wr_split(const char *text, int how, const char *start, char ***titles, char ***bodies, int **chapter);
void wr_pieces_free(int n, char **titles, char **bodies, int *chapter);

#endif
