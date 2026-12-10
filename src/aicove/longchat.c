/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Long chats, as AIcove's summary.py: when a chat fills most of the model's context, the older
 * messages are summarised by the loaded model itself and the persona gets that summary instead of
 * them; the newest part stays word for word. The chat on screen stays complete. The summary is kept
 * with the chat (its text, how many messages it covers, a fingerprint of those) and shown as
 * "So far" above the chat, where it can be edited or dropped. Editing or deleting one of the covered
 * messages drops it too, and the next message makes a new one.
 *
 * The same steps and numbers as there; the waiting is callbacks here (curl through sx_run_async):
 * the context from /props, tokens counted by /tokenize, the summary by /v1/chat/completions. */
#define _GNU_SOURCE
#include "longchat.h"
#include "chat.h"
#include "stream.h"
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* word for word from AIcove's summary.py (INSTRUCTIONS, HEADER) */
static const char INSTRUCTIONS[] =
    "You keep the running summary of a long conversation between a user and an AI character or assistant. The older messages will be deleted and replaced by your summary, so anything you leave out is lost.\n"
    "\n"
    "Write the updated summary. Keep, in chronological order:\n"
    "- who the participants are and how they relate, including any persona or role being played\n"
    "- facts, names, places, numbers, dates and decisions that were established\n"
    "- the current state of things: where the story or task stands right now, and what is unresolved\n"
    "- what each side wants, promised, refused or is angry about, including running jokes and grudges\n"
    "- instructions the user gave about style, format or behaviour\n"
    "- exact wording of phrases, terms or quotations that matter\n"
    "- files that were read or written, and what was found in them, when it still matters\n"
    "\n"
    "Summarise faithfully whatever the content is. Do not judge, soften, warn or leave things out because they are dark, sexual or offensive. Do not comment, do not address anyone, do not continue the conversation. Dense plain prose, no headings. At most %d words.";
const char LC_HEADER[] =
    "[Summary of the earlier part of this conversation. The original messages are no longer visible to you; treat this as what has happened so far.]";

/* ---- the messages: those saved with the chat (yours, answers, pictures), not notes ---- */
static int is_saved(SxWidget *chat, int i)
{
    int w = chat_who(chat, i);
    return (w == CHAT_YOU || w == CHAT_MODEL || w == CHAT_PICTURE) && (*chat_text(chat, i) || chat_picture(chat, i));
}

int lc_saved(SxWidget *chat)
{
    int n = 0;
    for (int i = 0; i < chat_count(chat); i++)
        n += is_saved(chat, i);
    return n;
}

int lc_index(SxWidget *chat, int n)
{
    for (int i = 0; i < chat_count(chat); i++)
        if (is_saved(chat, i) && n-- == 0)
            return i;
    return chat_count(chat);
}

/* the widget's indexes of the saved messages (malloc'd), how many */
static int saved_list(SxWidget *chat, int **out)
{
    int n = 0, *idx = malloc(sizeof *idx * (size_t) (chat_count(chat) + 1));
    for (int i = 0; idx && i < chat_count(chat); i++)
        if (is_saved(chat, i))
            idx[n++] = i;
    *out = idx;
    return n;
}

/* One message as a line of the transcript the summary is made from ("" a picture: never sent) */
static char *line_of(SxWidget *chat, int i)
{
    char *s = NULL;
    int w = chat_who(chat, i);
    if (w == CHAT_YOU || w == CHAT_MODEL) {
        const char *picture = w == CHAT_YOU && chat_picture(chat, i) ? " (with a picture)" : "";
        if (asprintf(&s, "%s%s: %s", w == CHAT_YOU ? "user" : "assistant", picture, chat_text(chat, i)) < 0)
            s = NULL;
    }
    return s ? s : strdup("");
}

/* the fingerprint of the first n saved messages */
static void digest(SxWidget *chat, int n, char out[17])
{
    uint64_t h = 1469598103934665603ULL;
    int *idx, k = saved_list(chat, &idx);
    for (int j = 0; j < n && j < k; j++) {
        int w = chat_who(chat, idx[j]);
        const char *who = w == CHAT_YOU ? (chat_picture(chat, idx[j]) ? "user (with a picture): " : "user: ")
                        : w == CHAT_MODEL ? "assistant: " : "picture: ";
        for (const char *p = who; *p; p++)
            h = (h ^ (unsigned char) *p) * 1099511628211ULL;
        for (const char *p = chat_text(chat, idx[j]); *p; p++)
            h = (h ^ (unsigned char) *p) * 1099511628211ULL;
        h = (h ^ 0) * 1099511628211ULL;
    }
    free(idx);
    snprintf(out, 17, "%016llx", (unsigned long long) h);
}

int lc_current(SxWidget *chat, const char **text)
{
    int covered = 0, edited = 0;
    const char *dg = NULL, *t = chat_summary(chat, &covered, &dg, &edited);
    *text = "";
    if (!t || covered <= 0 || covered > lc_saved(chat))
        return 0;
    const char *p = t;
    while (*p == ' ' || *p == '\n' || *p == '\t')
        p++;
    char now[17];
    digest(chat, covered, now);
    if (!*p || !dg || strcmp(dg, now))
        return 0;
    *text = t;
    return covered;
}

void lc_set_text(SxWidget *chat, const char *text)
{
    const char *old;
    int covered = lc_current(chat, &old);
    if (!covered)
        return;
    char *t = strdup(text), dg[17];
    if (!t)
        return;
    sx_trim(t);
    digest(chat, covered, dg);
    chat_summary_set(chat, t, covered, dg, 1);
    free(t);
}

/* ---- llama-server, asked through curl ---- */
typedef void (*Answered)(SxJson *j, const char *why, void *data);   /* j NULL: why */
typedef struct {
    Answered cb;
    void *data;
} Ask;

static pid_t ASKING;                /* the curl running for lc_keep_up (Stop ends it) */

static void asked(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    Ask *k = data;
    ASKING = 0;
    SxJson *j = code == 0 && out ? sx_json_parse(out, (size_t) -1, NULL) : NULL;
    const char *err = sx_json_str(sx_json_get(sx_json_get(j, "error"), "message"));
    char why[400];
    if (code != 0 || !j || err) {
        if (err)
            snprintf(why, sizeof why, "llama-server: %.300s", err);
        else if (code == 7)
            snprintf(why, sizeof why, "%s", _("No model runs."));
        else
            snprintf(why, sizeof why, "llama-server: curl %d", code);
        sx_json_free(j);
        k->cb(NULL, why, k->data);
    } else {
        k->cb(j, NULL, k->data);
        sx_json_free(j);
    }
    free(k);
}

/* body NULL: a GET; body is freed */
static void ask(SxApp *app, const char *path, SxJson *body, int seconds, Answered cb, void *data)
{
    Ask *k = malloc(sizeof *k);
    char *raw = body ? sx_json_write(body, 0) : NULL, *text = raw ? ai_request(raw) : NULL;
    free(raw);
    sx_json_free(body);
    if (!k || (body && !text)) {
        free(k);
        free(text);
        cb(NULL, "out of memory", data);
        return;
    }
    k->cb = cb;
    k->data = data;
    char secs[16];
    snprintf(secs, sizeof secs, "%d", seconds);
    char *post[] = { "curl", "-s", "--max-time", secs, "-H", "Content-Type: application/json",
                     "--data-binary", "@-", (char *) ai_url(path), NULL };
    char *get[] = { "curl", "-s", "--max-time", secs, (char *) ai_url(path), NULL };
    pid_t pid = sx_run_async(app, text ? post : get, text, NULL, SX_RUN_QUIET, asked, k);
    free(text);
    if (pid < 0) {
        free(k);
        cb(NULL, "curl couldn't start", data);
        return;
    }
    ASKING = pid;
}

static int n_ctx_of(SxJson *j)
{
    long n = sx_json_int(sx_json_get(sx_json_get(j, "default_generation_settings"), "n_ctx"), 0);
    return n > 0 ? (int) n : 0;
}

static void count(SxApp *app, const char *text, Answered cb, void *data)
{
    SxJson *b = sx_json_new_object();
    sx_json_set(b, "content", sx_json_new_string(text));
    ask(app, "/tokenize", b, 60, cb, data);
}

static int tokens_of(SxJson *j) { return (int) sx_json_len(sx_json_get(j, "tokens")); }

/* the lines as sent, from message from on, joined; how many lines */
static char *joined(SxWidget *chat, const int *idx, int from, int to, int *lines, size_t *chars)
{
    size_t cap = 1, len = 0;
    for (int j = from; j < to; j++)
        cap += strlen(chat_text(chat, idx[j])) + 16;
    char *s = malloc(cap);
    if (!s)
        return NULL;
    *s = 0;
    *lines = 0;
    for (int j = from; j < to; j++) {
        char *l = line_of(chat, idx[j]);
        len += (size_t) snprintf(s + len, cap - len, "%s%s", j > from ? "\n" : "", l);
        free(l);
        (*lines)++;
    }
    if (chars)
        *chars = len;
    return s;
}

/* What a picture takes in the context of a model that sees (roughly; it depends on the model). */
#define PICTURE_TOKENS 1200

static int pictures_in(SxWidget *chat, const int *idx, int from, int to)
{
    int n = 0;
    for (int j = from; j < to; j++)
        n += chat_who(chat, idx[j]) == CHAT_YOU && chat_picture(chat, idx[j]);
    return n;
}

/* ---- usage: for the meter ---- */
typedef struct {
    SxApp *app;
    SxWidget *chat;
    char *base, *live;
    int lines, n_ctx, used, pics;
    void (*done)(int used, int n_ctx, void *data);
    void *data;
} Usage;

static void usage_end(Usage *u, int used)
{
    u->done(used, used < 0 ? 0 : u->n_ctx, u->data);
    free(u->base);
    free(u->live);
    free(u);
}

static void usage_live(SxJson *j, const char *why, void *data)
{
    Usage *u = data;
    if (!j) {
        usage_end(u, -1);
        return;
    }
    usage_end(u, u->used + tokens_of(j) + 8 * u->lines + PICTURE_TOKENS * u->pics);
    (void) why;
}

static void usage_base(SxJson *j, const char *why, void *data)
{
    Usage *u = data;
    (void) why;
    if (!j) {
        usage_end(u, -1);
        return;
    }
    u->used = tokens_of(j);
    if (u->lines)
        count(u->app, u->live, usage_live, u);
    else
        usage_end(u, u->used);
}

static void usage_props(SxJson *j, const char *why, void *data)
{
    Usage *u = data;
    (void) why;
    u->n_ctx = n_ctx_of(j);
    if (!j || !u->n_ctx) {
        usage_end(u, -1);
        return;
    }
    count(u->app, u->base, usage_base, u);
}

void lc_usage(SxApp *app, SxWidget *chat, const char *fixed,
              void (*done)(int used, int n_ctx, void *data), void *data)
{
    Usage *u = calloc(1, sizeof *u);
    if (!u) {
        done(-1, 0, data);
        return;
    }
    u->app = app;
    u->chat = chat;
    u->done = done;
    u->data = data;
    const char *text;
    int covered = lc_current(chat, &text), *idx, n = saved_list(chat, &idx);
    if (asprintf(&u->base, "%s\n%s", fixed ? fixed : "", text) < 0)
        u->base = NULL;
    u->live = idx ? joined(chat, idx, covered, n, &u->lines, NULL) : NULL;
    u->pics = idx ? pictures_in(chat, idx, covered, n) : 0;
    free(idx);
    if (!u->base || !u->live) {
        usage_end(u, -1);
        return;
    }
    ask(app, "/props", NULL, 20, usage_props, u);
}

/* ---- keep up ---- */
typedef struct {
    SxApp *app;
    SxWidget *chat;
    char *fixed;
    int now, cancelled;
    void (*say)(const char *text, void *data);
    void (*done)(int changed, const char *error, void *data);
    void *data;
    int *idx, n, covered, cut, n_ctx, base;
    char *text;                     /* the summary so far, then the new one */
    char **pieces;
    int npieces, pi, retry;
} Keep;

static Keep *KEEP;                  /* the one running */

int lc_busy(void) { return KEEP != NULL; }

static void keep_end(Keep *k, int changed, const char *why)
{
    KEEP = NULL;
    if (k->cancelled) {
        changed = 0;
        why = "stopped";
    }
    k->say("", k->data);
    k->done(changed, why, k->data);
    free(k->fixed);
    free(k->idx);
    free(k->text);
    for (int i = 0; i < k->npieces; i++)
        free(k->pieces[i]);
    free(k->pieces);
    free(k);
}

static int sum_cancel(void);       /* an lc_sum_up running: marked stopped; 0 none */

void lc_cancel(void)
{
    if (KEEP)
        KEEP->cancelled = 1;
    else if (!sum_cancel())
        return;
    if (ASKING > 0)
        kill(-ASKING, SIGTERM);
}

static void summarise_piece(Keep *k);

/* the summary's text: without <think> … </think>, trimmed (malloc'd) */
static char *without_thinking(const char *s)
{
    char *t = strdup(s ? s : ""), *a;
    if (!t)
        return NULL;
    while ((a = strstr(t, "<think>"))) {
        char *b = strstr(a, "</think>");
        if (!b)
            break;
        memmove(a, b + 8, strlen(b + 8) + 1);
    }
    sx_trim(t);
    return t;
}

static void summarised(SxJson *j, const char *why, void *data)
{
    Keep *k = data;
    if (k->cancelled || !j) {
        keep_end(k, 0, why);
        return;
    }
    const char *content = sx_json_str(sx_json_get(sx_json_get(sx_json_at(sx_json_get(j, "choices"), 0),
                                                              "message"), "content"));
    char *text = without_thinking(content);
    if (!text || !*text) {
        free(text);
        if (!k->retry) {            /* The template ignored the switch: give it room to think and answer. */
            k->retry = 1;
            summarise_piece(k);
            return;
        }
        keep_end(k, 0, "the model returned no summary");
        return;
    }
    free(k->text);
    k->text = text;
    k->retry = 0;
    if (++k->pi < k->npieces) {
        summarise_piece(k);
        return;
    }
    char dg[17];
    digest(k->chat, k->cut, dg);
    chat_summary_set(k->chat, k->text, k->cut, dg, 0);
    keep_end(k, 1, NULL);
}

/* the request that sums up one piece: the instructions, the summary so far and the next part
 * (retry: room to think and answer); NULL out of memory */
static SxJson *summary_request(const char *so_far, const char *piece, int retry)
{
    char *prompt = NULL, *instr = NULL;
    if (asprintf(&prompt, "Summary so far:\n%s\n\nNext part of the conversation:\n%s\n\nWrite the updated summary now.",
                 so_far && *so_far ? so_far : "(nothing yet)", piece) < 0)
        prompt = NULL;
    if (asprintf(&instr, INSTRUCTIONS, LC_WORDS) < 0)
        instr = NULL;
    if (!prompt || !instr) {
        free(prompt);
        free(instr);
        return NULL;
    }
    SxJson *req = sx_json_new_object(), *msgs = sx_json_new_array(), *m;
    m = sx_json_new_object();
    sx_json_set(m, "role", sx_json_new_string("system"));
    sx_json_set(m, "content", sx_json_new_string(instr));
    sx_json_push(msgs, m);
    m = sx_json_new_object();
    sx_json_set(m, "role", sx_json_new_string("user"));
    sx_json_set(m, "content", sx_json_new_string(prompt));
    sx_json_push(msgs, m);
    free(prompt);
    free(instr);
    sx_json_set(req, "messages", msgs);
    sx_json_set(req, "temperature", sx_json_new_double(0.3));
    sx_json_set(req, "max_tokens", sx_json_new_int(retry ? LC_WORDS * 2 + 4000 : LC_WORDS * 2));
    sx_json_set(req, "stream", sx_json_new_bool(0));
    /* Thinking models would otherwise spend the whole answer on thinking. */
    SxJson *kw = sx_json_new_object();
    sx_json_set(kw, "enable_thinking", sx_json_new_bool(0));
    sx_json_set(req, "chat_template_kwargs", kw);
    return req;
}

static void summarise_piece(Keep *k)
{
    SxJson *req = summary_request(k->text, k->pieces[k->pi], k->retry);
    if (!req) {
        keep_end(k, 0, "out of memory");
        return;
    }
    ask(k->app, "/v1/chat/completions", req, 900, summarised, k);
}

/* the first bytes of s, at most n, whole characters (malloc'd) */
static char *cut_at(const char *s, size_t n)
{
    size_t len = strlen(s);
    if (len > n) {
        len = n;
        while (len && ((unsigned char) s[len] & 0xC0) == 0x80)
            len--;
    }
    return strndup(s, len);
}

static void keep_live(SxJson *j, const char *why, void *data)
{
    Keep *k = data;
    if (k->cancelled || !j) {
        keep_end(k, 0, why);
        return;
    }
    int lines;
    size_t chars;
    char *all = joined(k->chat, k->idx, k->covered, k->n, &lines, &chars);
    free(all);
    double live = tokens_of(j) + 8.0 * lines + PICTURE_TOKENS * pictures_in(k->chat, k->idx, k->covered, k->n);
    if (k->base + live <= LC_TRIGGER * k->n_ctx && !k->now) {
        keep_end(k, 0, NULL);
        return;
    }
    /* Walk back from the newest message until the share to keep is full; the kept part starts
     * with a message of the user's. */
    size_t sum = chars > (size_t) (lines - 1) && lines ? chars - (size_t) (lines - 1) : chars;   /* the lines, not their joins */
    double per_char = live / (double) (sum ? sum : 1);
    double budget = LC_KEEP * k->n_ctx, used = 0;
    if (k->now && live / 2 < budget)
        budget = live / 2;
    int cut = -1;
    for (int i = k->n - 1; i > k->covered; i--) {
        char *l = line_of(k->chat, k->idx[i]);
        used += (double) strlen(l) * per_char + 8 +
                (chat_who(k->chat, k->idx[i]) == CHAT_YOU && chat_picture(k->chat, k->idx[i]) ? PICTURE_TOKENS : 0);
        free(l);
        if (used > budget && cut >= 0)
            break;
        if (chat_who(k->chat, k->idx[i]) == CHAT_YOU)
            cut = i;
    }
    if (cut < 0 || cut <= k->covered) {
        keep_end(k, 0, NULL);
        return;
    }
    k->cut = cut;
    char said[200];
    snprintf(said, sizeof said, "The chat is getting long — summarising %d older messages…", cut - k->covered);
    k->say(said, k->data);
    /* The old part goes in pieces the model can take in one go. */
    size_t piece_chars = (size_t) (0.5 * k->n_ctx / (per_char > 0.01 ? per_char : 0.01));
    k->pieces = calloc((size_t) (cut - k->covered + 1), sizeof *k->pieces);
    char *piece = NULL;
    size_t plen = 0;
    for (int i = k->covered; k->pieces && i <= cut; i++) {
        char *line = i < cut ? line_of(k->chat, k->idx[i]) : NULL;
        if (line && !*line) {       /* a picture: not in the talk */
            free(line);
            continue;
        }
        if (!line || (plen && plen + strlen(line) > piece_chars)) {
            if (piece)
                k->pieces[k->npieces++] = cut_at(piece, piece_chars * 2);
            free(piece);
            piece = NULL;
            plen = 0;
        }
        if (line) {
            size_t ll = strlen(line);
            char *more = realloc(piece, plen + ll + 3);
            if (more) {
                piece = more;
                memcpy(piece + plen, line, ll);
                memcpy(piece + plen + ll, "\n\n", 3);
                plen += ll + 2;
            }
            free(line);
        }
    }
    free(piece);
    if (!k->npieces) {
        keep_end(k, 0, NULL);
        return;
    }
    k->pi = 0;
    summarise_piece(k);
}

static void keep_base(SxJson *j, const char *why, void *data)
{
    Keep *k = data;
    if (k->cancelled || !j) {
        keep_end(k, 0, why);
        return;
    }
    k->base = tokens_of(j);
    int lines;
    char *all = joined(k->chat, k->idx, k->covered, k->n, &lines, NULL);
    if (!all) {
        keep_end(k, 0, "out of memory");
        return;
    }
    count(k->app, all, keep_live, k);
    free(all);
}

static void keep_props(SxJson *j, const char *why, void *data)
{
    Keep *k = data;
    if (k->cancelled || !j) {
        keep_end(k, 0, why);
        return;
    }
    k->n_ctx = n_ctx_of(j);
    if (!k->n_ctx) {
        keep_end(k, 0, "llama-server: no n_ctx in /props");
        return;
    }
    char *base = NULL;
    if (asprintf(&base, "%s\n%s", k->fixed, k->text ? k->text : "") < 0) {
        keep_end(k, 0, "out of memory");
        return;
    }
    count(k->app, base, keep_base, k);
    free(base);
}

void lc_keep_up(SxApp *app, SxWidget *chat, const char *fixed, int now,
                void (*say)(const char *text, void *data),
                void (*done)(int changed, const char *error, void *data), void *data)
{
    const char *text;
    int covered = lc_current(chat, &text);
    if (KEEP || lc_saved(chat) - covered < 4) {
        done(0, NULL, data);
        return;
    }
    Keep *k = calloc(1, sizeof *k);
    if (!k) {
        done(0, "out of memory", data);
        return;
    }
    k->app = app;
    k->chat = chat;
    k->fixed = strdup(fixed ? fixed : "");
    k->now = now;
    k->say = say;
    k->done = done;
    k->data = data;
    k->covered = covered;
    k->text = strdup(text);
    k->n = saved_list(chat, &k->idx);
    KEEP = k;
    if (!k->fixed || !k->text || !k->idx) {
        keep_end(k, 0, "out of memory");
        return;
    }
    ask(app, "/props", NULL, 20, keep_props, k);
}

/* ---- one answer's tool rounds: counted, and their older part summed up ---- */
typedef struct {
    SxApp *app;
    void (*done)(int tokens, int n_ctx, void *data);
    void *data;
    char *text;
    int n_ctx;
} Count;

static void counted(SxJson *j, const char *why, void *data)
{
    (void) why;
    Count *c = data;
    if (j)
        c->done(tokens_of(j), c->n_ctx, c->data);
    else
        c->done(-1, 0, c->data);
    free(c->text);
    free(c);
}

static void count_props(SxJson *j, const char *why, void *data)
{
    (void) why;
    Count *c = data;
    c->n_ctx = n_ctx_of(j);
    if (!j || !c->n_ctx) {
        c->done(-1, 0, c->data);
        free(c->text);
        free(c);
        return;
    }
    count(c->app, c->text, counted, c);
}

void lc_count(SxApp *app, const char *text, void (*done)(int tokens, int n_ctx, void *data), void *data)
{
    Count *c = calloc(1, sizeof *c);
    if (!c || !(c->text = strdup(text ? text : ""))) {
        free(c);
        done(-1, 0, data);
        return;
    }
    c->app = app, c->done = done, c->data = data;
    ask(app, "/props", NULL, 20, count_props, c);
}

/* the same as ask(), waiting; NULL and why */
static SxJson *ask_now(const char *path, SxJson *body, int seconds, char *why, size_t wn)
{
    char *raw = body ? sx_json_write(body, 0) : NULL, *text = raw ? ai_request(raw) : NULL, *out = NULL;
    free(raw);
    sx_json_free(body);
    if (body && !text) {
        snprintf(why, wn, "out of memory");
        return NULL;
    }
    char secs[16];
    snprintf(secs, sizeof secs, "%d", seconds);
    char *post[] = { "curl", "-s", "--max-time", secs, "-H", "Content-Type: application/json",
                     "--data-binary", "@-", (char *) ai_url(path), NULL };
    char *get[] = { "curl", "-s", "--max-time", secs, (char *) ai_url(path), NULL };
    int code = sx_run(text ? post : get, text, NULL, SX_RUN_QUIET, &out);
    free(text);
    SxJson *j = code == 0 && out ? sx_json_parse(out, (size_t) -1, NULL) : NULL;
    sx_run_free(out);
    const char *err = sx_json_str(sx_json_get(sx_json_get(j, "error"), "message"));
    if (code != 0 || !j || err) {
        if (err)
            snprintf(why, wn, "llama-server: %.300s", err);
        else
            snprintf(why, wn, code == 7 ? "No model runs." : "llama-server: curl %d", code);
        sx_json_free(j);
        return NULL;
    }
    return j;
}

int lc_count_now(const char *text, int *n_ctx)
{
    char why[400];
    *n_ctx = 0;
    SxJson *p = ask_now("/props", NULL, 20, why, sizeof why);
    *n_ctx = n_ctx_of(p);
    sx_json_free(p);
    if (!*n_ctx)
        return -1;
    SxJson *b = sx_json_new_object();
    sx_json_set(b, "content", sx_json_new_string(text ? text : ""));
    SxJson *t = ask_now("/tokenize", b, 60, why, sizeof why);
    int n = t ? tokens_of(t) : -1;
    sx_json_free(t);
    return n;
}

/* text added to the end of *s (malloc'd, grown) */
static void add_text(char **s, size_t *len, size_t *cap, const char *t)
{
    size_t tl = strlen(t);
    if (!*s || *len + tl + 1 > *cap) {
        size_t nc = *cap ? *cap : 256;
        while (*len + tl + 1 > nc)
            nc *= 2;
        char *more = realloc(*s, nc);
        if (!more)
            return;
        *s = more, *cap = nc;
        if (!*len)
            **s = 0;
    }
    memcpy(*s + *len, t, tl + 1);
    *len += tl;
}

char *lc_tools_transcript(const SxJson *msgs, int from, int to)
{
    char *s = NULL;
    size_t len = 0, cap = 0;
    add_text(&s, &len, &cap, "");
    for (int i = from; i < to && i < (int) sx_json_len(msgs); i++) {
        const SxJson *m = sx_json_at(msgs, (size_t) i);
        const char *role = sx_json_str_or(sx_json_get(m, "role"), "");
        const char *content = sx_json_str_or(sx_json_get(m, "content"), "");
        if (len)
            add_text(&s, &len, &cap, "\n\n");
        add_text(&s, &len, &cap, strcmp(role, "tool") ? "assistant: " : "tool: ");
        add_text(&s, &len, &cap, content);
        const SxJson *calls = strcmp(role, "tool") ? sx_json_get(m, "tool_calls") : NULL;
        for (size_t c = 0; c < sx_json_len(calls); c++) {
            const SxJson *fn = sx_json_get(sx_json_at(calls, c), "function");
            add_text(&s, &len, &cap, *content || c ? " (asks for " : "(asks for ");
            add_text(&s, &len, &cap, sx_json_str_or(sx_json_get(fn, "name"), "?"));
            add_text(&s, &len, &cap, " ");
            add_text(&s, &len, &cap, sx_json_str_or(sx_json_get(fn, "arguments"), "{}"));
            add_text(&s, &len, &cap, ")");
        }
    }
    return s;
}

/* transcript in pieces the model can take in one go (half its context; ~3 characters a token,
 * on the safe side), at line ends where it can; how many */
static int pieces_of(const char *transcript, int n_ctx, char ***out)
{
    size_t piece_chars = (size_t) (0.5 * n_ctx * 3), len = strlen(transcript);
    if (piece_chars < 2000)
        piece_chars = 2000;
    int n = 0, cap = (int) (len / piece_chars) + 2;
    char **p = calloc((size_t) cap, sizeof *p);
    if (!p)
        return 0;
    const char *at = transcript;
    while (*at && n < cap) {
        size_t left = strlen(at), take = left;
        if (left > piece_chars) {
            take = piece_chars;
            const char *nl = at + take;
            while (nl > at + piece_chars / 2 && *nl != '\n')
                nl--;
            if (*nl == '\n')
                take = (size_t) (nl - at);
        }
        p[n++] = cut_at(at, take);
        at += strlen(p[n - 1]);
        while (*at == '\n')
            at++;
    }
    *out = p;
    return n;
}

typedef struct {
    SxApp *app;
    void (*done)(char *summary, const char *why, void *data);
    void *data;
    char *text, **pieces;
    int npieces, pi, retry, cancelled;
} Sum;

static Sum *SUM;                    /* the one running (Stop: lc_cancel) */

static int sum_cancel(void)
{
    if (!SUM)
        return 0;
    SUM->cancelled = 1;
    return 1;
}

static void sum_end(Sum *u, const char *why)
{
    SUM = NULL;
    char *text = why || u->cancelled ? NULL : u->text;
    if (u->cancelled)
        why = "stopped";
    if (!text)
        free(u->text);
    u->done(text, why, u->data);
    for (int i = 0; i < u->npieces; i++)
        free(u->pieces[i]);
    free(u->pieces);
    free(u);
}

static void sum_piece(Sum *u);

static void sum_answered(SxJson *j, const char *why, void *data)
{
    Sum *u = data;
    if (u->cancelled || !j) {
        sum_end(u, why ? why : "stopped");
        return;
    }
    char *text = without_thinking(sx_json_str(sx_json_get(sx_json_get(sx_json_at(sx_json_get(j, "choices"), 0),
                                                                      "message"), "content")));
    if (!text || !*text) {
        free(text);
        if (!u->retry) {
            u->retry = 1;
            sum_piece(u);
            return;
        }
        sum_end(u, "the model returned no summary");
        return;
    }
    free(u->text);
    u->text = text;
    u->retry = 0;
    if (++u->pi < u->npieces)
        sum_piece(u);
    else
        sum_end(u, NULL);
}

static void sum_piece(Sum *u)
{
    SxJson *req = summary_request(u->text, u->pieces[u->pi], u->retry);
    if (!req) {
        sum_end(u, "out of memory");
        return;
    }
    ask(u->app, "/v1/chat/completions", req, 900, sum_answered, u);
}

void lc_sum_up(SxApp *app, const char *so_far, const char *transcript, int n_ctx,
               void (*done)(char *summary, const char *why, void *data), void *data)
{
    Sum *u = calloc(1, sizeof *u);
    if (!u || SUM || KEEP || !(u->text = strdup(so_far ? so_far : ""))) {
        free(u);
        done(NULL, "busy", data);
        return;
    }
    u->app = app, u->done = done, u->data = data;
    u->npieces = pieces_of(transcript ? transcript : "", n_ctx, &u->pieces);
    if (!u->npieces) {
        free(u->text);
        free(u);
        done(NULL, "nothing to sum up", data);
        return;
    }
    SUM = u;
    sum_piece(u);
}

char *lc_sum_up_now(const char *so_far, const char *transcript, int n_ctx, char *why, size_t wn)
{
    char **pieces, *text = strdup(so_far ? so_far : "");
    int n = pieces_of(transcript ? transcript : "", n_ctx, &pieces);
    *why = 0;
    for (int i = 0; i < n && text && !*why; i++) {
        char *got = NULL;
        for (int retry = 0; retry < 2 && !got && !*why; retry++) {
            SxJson *j = ask_now("/v1/chat/completions", summary_request(text, pieces[i], retry), 900, why, wn);
            got = without_thinking(sx_json_str(sx_json_get(sx_json_get(sx_json_at(sx_json_get(j, "choices"), 0),
                                                                       "message"), "content")));
            sx_json_free(j);
            if (got && !*got) {
                free(got);
                got = NULL;
            }
        }
        if (!got && !*why)
            snprintf(why, wn, "the model returned no summary");
        if (got) {
            free(text);
            text = got;
        }
    }
    for (int i = 0; i < n; i++)
        free(pieces[i]);
    if (n)
        free(pieces);
    if (!n && !*why)
        snprintf(why, wn, "nothing to sum up");
    if (*why) {
        free(text);
        return NULL;
    }
    return text;
}
