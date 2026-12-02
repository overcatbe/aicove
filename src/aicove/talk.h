/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The Writing window's talk: a persona reads the open chapter and talks about it (talk.c) */
#ifndef AICOVESX_TALK_H
#define AICOVESX_TALK_H
#include "writing.h"
#include "suggest.h"

typedef struct {
    WrProject *(*project)(void);        /* the story shown (NULL none) */
    const char *(*file)(void);          /* its chapter in the editor ("" none) */
    void (*save)(void);                 /* what was typed into its file first */
    void (*status)(const char *text);
    SxWidget *editor;
    char *(*text)(void);                /* the chapter as its file has it (changes waiting left out) */
    size_t (*to_file)(size_t at);       /* a place in the editor as a place in that text */
    int (*suggest)(Sug *s, int n);      /* changes for the open chapter: how many went in */
} TalkHost;

void talk_init(SxApp *app, SxWindow *win, const TalkHost *host);   /* its widgets, in win */
void talk_place(int x, int y, int w, int h);
void talk_show(int on);
int talk_shown(void);                   /* as it was left (remembered) */
void talk_widgets(int on);              /* its widgets shown or not (the Memory tab instead), nothing kept */
void talk_project_changed(void);        /* its persona */
void talk_chapter_changed(void);        /* its talk (once an answer coming is in) */
int talk_key(KeySym ks, unsigned state);    /* Enter in its box sends: 1 taken */
void talk_close(void);                  /* an answer coming stops; the widgets go with the window */

#endif
