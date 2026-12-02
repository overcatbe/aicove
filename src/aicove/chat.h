/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The chat: bubbles, wrapped, scrolled, held at the bottom while an answer comes (chat.c) */
#ifndef AICOVESX_CHAT_H
#define AICOVESX_CHAT_H
#include "slynx.h"

/* a note: an error (red); info: what a tool did (grey); both no bubble, not sent, not saved.
 * a picture: its file (in the chat's folder, chat_set_dir), shown; saved, not sent */
enum { CHAT_YOU, CHAT_MODEL, CHAT_NOTE, CHAT_INFO, CHAT_PICTURE };

SxWidget *chat_new(SxWindow *win, const char *empty);   /* empty: shown while there's nothing */
int chat_add(SxWidget *w, int who, const char *text);    /* its index */
void chat_append(SxWidget *w, int i, const char *text);  /* more of it (an answer as it comes) */
void chat_set(SxWidget *w, int i, const char *text);
/* an answer's thinking: more of it as it comes (its fold opens), all of it (a saved chat: folded) */
void chat_think_add(SxWidget *w, int i, const char *words);
void chat_think_set(SxWidget *w, int i, const char *words);
const char *chat_think(SxWidget *w, int i);             /* "" none */
/* yours: a picture that goes with it (its name in the chat's folder, pictures/you-….png); NULL none */
void chat_set_picture(SxWidget *w, int i, const char *name);
const char *chat_picture(SxWidget *w, int i);
void chat_remove(SxWidget *w, int i);
void chat_clear(SxWidget *w);
int chat_count(SxWidget *w);
int chat_who(SxWidget *w, int i);
const char *chat_text(SxWidget *w, int i);
void chat_to_end(SxWidget *w);                           /* scroll to the last one */
void chat_set_dir(SxWidget *w, const char *dir);         /* where its pictures' names are from */
/* the icons under a message: yours copy, edit, delete; an answer copy, edit, again, 👍, 👎, ★ */
enum { CHAT_A_COPY, CHAT_A_EDIT, CHAT_A_DELETE, CHAT_A_AGAIN, CHAT_A_UP, CHAT_A_DOWN, CHAT_A_STAR, CHAT_A_LISTEN,
       CHAT_N_ACTIONS };
void chat_listen(SxWidget *w, int on);          /* answers get 🔊 (the persona has a voice) */
void chat_unmark(SxWidget *w, int i, int action);
/* right-click a message → Remember: which (MEMORY_*) memory its words go into */
void chat_on_remember(SxWidget *w, void (*cb)(SxWidget *w, int i, int which, void *data), void *data);
void chat_copy_only(SxWidget *w);                  /* under each message only Copy (the Writing talk) */
void chat_on_action(SxWidget *w, void (*cb)(SxWidget *w, int i, int action, void *data), void *data);
void chat_mark(SxWidget *w, int i, int action);         /* 👍, 👎 or ★ shown as done on message i */
/* the icon at a picture's corner clicked: cb(chat, its name) */
void chat_on_picture(SxWidget *w, void (*cb)(SxWidget *w, const char *picture, void *data), void *data);
int chat_at_end(SxWidget *w);
/* a long chat's summary (longchat.c): its words, how many saved messages it covers, their
 * fingerprint, edited by you; text NULL: none. Kept with the chat, saved with it */
void chat_summary_set(SxWidget *w, const char *text, int covered, const char *digest, int edited);
const char *chat_summary(SxWidget *w, int *covered, const char **digest, int *edited);   /* NULL none */
/* the "So far" box at the top shown (the summary is valid), whose it is; edit / drop clicked:
 * the action callback with i -1 and CHAT_A_EDIT / CHAT_A_DELETE */
void chat_sofar(SxWidget *w, int shown, const char *name);                            /* scrolled to the bottom (it follows new text) */

#endif
