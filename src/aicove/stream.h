/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* An answer as it comes: curl -N to llama-server, read line by line (stream.c) */
#ifndef AICOVESX_STREAM_H
#define AICOVESX_STREAM_H
#include "slynx.h"

#define AI_SERVER "http://127.0.0.1:8080"  /* where slynxsys runs llama-server */
/* the server's address and a path on it ("/v1/models"); AICOVESX_SERVER=http://… instead (tests) */
const char *ai_url(const char *path);
char *ai_request(const char *request);         /* with the model's name when its server wants one (malloc'd) */

typedef struct Stream Stream;
typedef struct {
    void (*piece)(const char *text, void *data);      /* a bit more of the answer */
    void (*thinking)(const char *words, void *data);    /* the model is thinking: more of its words (NULL: busy) */
    void (*done)(const char *error, void *data);        /* the end: error NULL when it went well */
    /* how it went, from llama-server's last message (before done; may not come): tokens, per second,
     * and how much of the model's context the chat takes now (its prompt and this answer; 0 unknown) */
    void (*stats)(int tokens, double per_second, int used, void *data);
    /* the model asked for tools (before done): a JSON array of {id, type, function: {name, arguments}} */
    void (*tool_calls)(const char *calls, void *data);
    void *data;
} StreamCalls;

/* request: the whole JSON body (stream: true in it); NULL when it can't start (calls.done not called) */
Stream *stream_start(SxApp *app, const char *request, const StreamCalls *calls);
void stream_stop(Stream *s);        /* ends it; done comes as usual, with error NULL */

#endif
