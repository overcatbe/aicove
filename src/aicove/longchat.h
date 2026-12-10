/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Long chats: the older messages summed up by the model itself, as AIcove's summary.py (longchat.c) */
#ifndef AICOVESX_LONGCHAT_H
#define AICOVESX_LONGCHAT_H
#include "slynx.h"

/* Summarise when the chat fills this share of the context; keep this share word for word. */
#define LC_TRIGGER 0.70
#define LC_KEEP 0.30
#define LC_WORDS 700
/* One answer's tools (machines, files, the web …) fill the context too: past LC_TRIGGER their older
 * rounds are summed up the same way and it goes on; past LC_LAST with nothing left to sum up, it
 * answers with what it has (one more round, without tools). No fixed number of rounds. */
#define LC_LAST 0.90

extern const char LC_HEADER[];      /* goes before the summary, after the system prompt */

/* the valid summary: how many saved messages it covers (0: none valid), its text */
int lc_current(SxWidget *chat, const char **text);
/* the chat widget's index of saved message number n (chat_count when there are fewer) */
int lc_index(SxWidget *chat, int n);
int lc_saved(SxWidget *chat);                  /* how many saved messages (yours, answers, pictures) */
void lc_set_text(SxWidget *chat, const char *text);     /* your own version of it */

/* (tokens the next request takes, the model's context): fixed is what goes with every request
 * besides the messages (system prompt, tools). done(-1, 0) when the server can't be asked */
void lc_usage(SxApp *app, SxWidget *chat, const char *fixed,
              void (*done)(int used, int n_ctx, void *data), void *data);

/* Summarise older messages if the chat has grown past LC_TRIGGER of the context, or now (asked
 * for by hand: then the older half at least). say: what's going on ("" done). done(changed, NULL),
 * or done(0, why) when llama-server couldn't be asked. One at a time. */
void lc_keep_up(SxApp *app, SxWidget *chat, const char *fixed, int now,
                void (*say)(const char *text, void *data),
                void (*done)(int changed, const char *error, void *data), void *data);
int lc_busy(void);
void lc_cancel(void);               /* ends it: done(0, "stopped"); and an lc_sum_up */

/* ---- one answer's tool rounds ---- */
/* the tokens text takes, and the model's context: done(tokens, n_ctx), (-1, 0) can't be asked */
void lc_count(SxApp *app, const char *text, void (*done)(int tokens, int n_ctx, void *data), void *data);
int lc_count_now(const char *text, int *n_ctx);     /* the same, waiting (jobs); -1 can't */
/* the tool messages msgs[from … to) (an assistant's calls, the tools' answers) as the lines a
 * summary is made from (malloc'd) */
char *lc_tools_transcript(const SxJson *msgs, int from, int to);
/* so_far ("" none) and that transcript summed up with the chat's own instructions, in pieces the
 * model can take: done(summary malloc'd, NULL) or done(NULL, why); Stop: lc_cancel */
void lc_sum_up(SxApp *app, const char *so_far, const char *transcript, int n_ctx,
               void (*done)(char *summary, const char *why, void *data), void *data);
char *lc_sum_up_now(const char *so_far, const char *transcript, int n_ctx, char *why, size_t wn);

#endif
