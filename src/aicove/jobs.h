/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A persona's jobs: tasks it does on its own at set times (jobs.c), run by cron through
 * aicove --job; their windows (jobwin.c) */
#ifndef AICOVESX_JOBS_H
#define AICOVESX_JOBS_H
#include "persona.h"
#include <time.h>

enum { WHEN_DAILY, WHEN_WEEKLY, WHEN_HOURLY, WHEN_EVERY, WHEN_ONCE, N_WHEN };

typedef struct {
    char id[96];                    /* its file's name without .txt */
    char name[128];
    int when;                       /* WHEN_* */
    int hour, minute;               /* daily, weekly, once */
    int weekday;                    /* weekly: 0 Sunday … 6 */
    int every;                      /* every: minutes (5 … 720) */
    int year, month, day;           /* once */
    int paused;
    int tools;                      /* TOOL_* (history.h): what it may use */
    char model[128];                /* the model it starts when none runs ("" the persona's) */
    char *task;                     /* what to do, in words (malloc'd, never NULL) */
    char *other;                    /* head lines it doesn't know, kept (never NULL) */
    /* how it went (jobs/<id>.state) */
    time_t last_run;
    char last_result[64];           /* the chat it wrote (chats/…), "" none */
    char last_error[300];
} Job;

int jobs_load(const Persona *p, Job **out);     /* by name; how many */
int job_load(const Persona *p, const char *id, Job *j);
void job_free(Job *j);
void jobs_free(Job *j, int n);
int job_save(const Persona *p, Job *j);         /* a new one (id ""): its id from the name; 0 = done */
int job_trash(const Persona *p, const Job *j);
void job_when_text(const Job *j, char *out, size_t n);     /* "daily at 07:00" */
time_t job_next(const Job *j, time_t now);      /* the next time it runs; 0 never (paused, past) */

/* cron: your crontab gets one line per job that isn't paused, marked "# aicove"; your own lines
 * stay as they are. AICOVESX_CRONTAB=<file>: into that file instead (tests). 0 = done */
int jobs_cron_sync(char *msg, size_t n);

/* aicove --job <persona>/<job>: runs it now, no window; the answer becomes a chat of its own.
 * Exit code 0 = done */
int job_run(const char *persona_id, const char *job_id);

#endif
