/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Saved chats: one plain text file each in the persona's chats/ folder, and a window listing them
 * (history.c) */
#ifndef AICOVESX_HISTORY_H
#define AICOVESX_HISTORY_H
#include "persona.h"

#define CHAT_FILE 64                /* a chat file's name: 2026-12-01-184512.txt */

/* the chat as it is into its file (file "": a new one, its name written back); 0 = done.
 * An empty chat writes nothing. */
/* the tools a chat (or a job) may use: TOOL_* bits; as text "web, pictures" */
enum { TOOL_WEB = 1, TOOL_PICTURES = 2, TOOL_VOICE = 4 };
/* a chat's own settings ride in the same number: thinking (set, and on or off), length and style
 * (0: as the persona has it, else LENGTHS / STYLES in main.c from 1) */
enum { CHAT_THINK_SET = 8, CHAT_THINK_ON = 16 };
#define CHAT_LENGTH(t) (((t) >> 5) & 3)
#define CHAT_STYLE(t) (((t) >> 7) & 3)
#define CHAT_WITH_LENGTH(t, v) (((t) & ~(3 << 5)) | ((v) & 3) << 5)
#define CHAT_WITH_STYLE(t, v) (((t) & ~(3 << 7)) | ((v) & 3) << 7)
void tools_text(int tools, char *out, size_t n);
int tools_parse(const char *text);

int history_save(const Persona *p, char file[CHAT_FILE], SxWidget *chat, int tools);
/* a chat's title: read, set (in its file: "title:" first; "" none; 0 done); for a chat that has no
 * file yet it waits for its first save (one per persona; "" forgets it) */
void history_title(const Persona *p, const char *file, char *out, size_t n);
int history_set_title(const Persona *p, const char *file, const char *title);
void history_pending_title(const char *persona_id, const char *title);
const char *history_pending(const char *persona_id);
/* a saved chat into the chat widget (cleared first), its tools into *tools; 0 = done */
int history_load(const Persona *p, const char *file, SxWidget *chat, int *tools);

/* a job's runs (the chats it wrote), newest first: files and "date time\tfirst words"; how many */
int history_runs(const Persona *p, const char *job, const char *task, char (*files)[CHAT_FILE], char (*lines)[300],
                 int max);

/* the window with the persona's chats, newest first: a click calls chosen(file) and closes it */
void history_window(SxApp *app, const Persona *p, void (*chosen)(const char *id, const char *file));
void history_window_close(void);
int history_trash(const Persona *p, const char *file);     /* a chat into the trash: 0 done */
int history_next_run(const Persona *p, const char *job);  /* the number its next run's title gets */
void history_model_name(const char *model, char *out, size_t n);   /* a model file's name in slynxsys (else the file's) */
/* told when the history window deleted a chat (the main window lets go of it if it's open) */
void history_on_deleted(void (*cb)(const char *id, const char *file));

#endif
