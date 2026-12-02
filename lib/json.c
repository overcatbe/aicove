/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* JSON, slynx's own: read it, walk it, build it, write it. No library: every slynx program
 * uses this one. Ideas taken from json-c (not its code): a depth limit, every size checked
 * before it grows, errors that say where and why, strict UTF-8 and \u escapes.
 *
 *   SxJson *j = sx_json_read_file(path, &err);     or sx_json_parse(text, len, &err)
 *   sx_json_str(sx_json_get(j, "name"))            NULL when it isn't there or isn't a string
 *   for (size_t i = 0; i < sx_json_len(arr); i++) sx_json_at(arr, i) …
 *   for (size_t i = 0; i < sx_json_len(obj); i++) sx_json_key_at(obj, i), sx_json_at(obj, i) …
 *   SxJson *o = sx_json_new_object(); sx_json_set(o, "k", sx_json_new_string("v"));
 *   char *text = sx_json_write(o, 1);  sx_json_write_file(path, o, 1);  sx_json_free(o);
 *
 * Strict on purpose: what isn't JSON is refused (no comments, no trailing commas, no NaN, no bare
 * control characters in strings, no broken UTF-8). Two things are mended instead of refused, because
 * a C string can't carry them and refusing a whole answer for one character would be worse: \u0000
 * and a lone surrogate half (\ud800 without its partner) become U+FFFD (�). The same key twice in
 * one object: sx_json_get gives the last one (as json-c and browsers do); walking it by
 * sx_json_key_at shows both.
 *
 * Limits: SX_JSON_DEPTH levels of nesting (a nasty file can't run the stack out), SX_JSON_FILE_MAX
 * bytes in a file. Numbers keep both a double and, when they're whole and fit, a long long, so a
 * file size of 40 GB stays exact. Numbers are read and written the C way (a dot), whatever the
 * locale says. */
#define _GNU_SOURCE
#include "json.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <locale.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct SxJson {
    SxJsonType type;
    union {
        int b;
        struct { double d; long long i; int whole; } num;
        struct { char *s; size_t len; } str;
        struct { SxJson **v; char **k; size_t n, cap; } c;     /* array (k NULL) or object */
    } u;
};

/* ---- making and freeing ---- */

static SxJson *node(SxJsonType t)
{
    SxJson *j = calloc(1, sizeof *j);
    if (j)
        j->type = t;
    return j;
}

void sx_json_free(SxJson *j)
{
    if (!j)
        return;
    if (j->type == SX_JSON_STRING) {
        free(j->u.str.s);
    } else if (j->type == SX_JSON_ARRAY || j->type == SX_JSON_OBJECT) {
        for (size_t i = 0; i < j->u.c.n; i++) {
            sx_json_free(j->u.c.v[i]);
            if (j->u.c.k)
                free(j->u.c.k[i]);
        }
        free(j->u.c.v);
        free(j->u.c.k);
    }
    free(j);
}

SxJson *sx_json_new_object(void) { return node(SX_JSON_OBJECT); }
SxJson *sx_json_new_array(void) { return node(SX_JSON_ARRAY); }
SxJson *sx_json_new_null(void) { return node(SX_JSON_NULL); }

SxJson *sx_json_new_bool(int b)
{
    SxJson *j = node(SX_JSON_BOOL);
    if (j)
        j->u.b = !!b;
    return j;
}

SxJson *sx_json_new_int(long long i)
{
    SxJson *j = node(SX_JSON_NUMBER);
    if (j) {
        j->u.num.i = i;
        j->u.num.d = (double) i;
        j->u.num.whole = 1;
    }
    return j;
}

SxJson *sx_json_new_double(double d)
{
    SxJson *j = node(SX_JSON_NUMBER);
    if (j)
        j->u.num.d = d;
    return j;
}

/* a string of n bytes (it may hold anything but a zero byte; callers give UTF-8) */
SxJson *sx_json_new_string_n(const char *s, size_t n)
{
    SxJson *j = node(SX_JSON_STRING);
    if (!j)
        return NULL;
    if (n == SIZE_MAX || !(j->u.str.s = malloc(n + 1))) {
        free(j);
        return NULL;
    }
    memcpy(j->u.str.s, s, n);
    j->u.str.s[n] = 0;
    j->u.str.len = n;
    return j;
}

SxJson *sx_json_new_string(const char *s)
{
    return sx_json_new_string_n(s ? s : "", s ? strlen(s) : 0);
}

/* room for one more in an array or object: the size is checked before it grows */
static int grow(SxJson *c)
{
    if (c->u.c.n < c->u.c.cap)
        return 1;
    size_t cap = c->u.c.cap ? c->u.c.cap : 4;
    if (c->u.c.cap) {
        if (cap > SIZE_MAX / 2 / sizeof(void *))
            return 0;
        cap *= 2;
    }
    SxJson **v = realloc(c->u.c.v, cap * sizeof *v);
    if (!v)
        return 0;
    c->u.c.v = v;
    if (c->type == SX_JSON_OBJECT) {
        char **k = realloc(c->u.c.k, cap * sizeof *k);
        if (!k)
            return 0;
        c->u.c.k = k;
    }
    c->u.c.cap = cap;
    return 1;
}

/* takes val (frees it when it can't add it) */
int sx_json_push(SxJson *arr, SxJson *val)
{
    if (!arr || arr->type != SX_JSON_ARRAY || !val || !grow(arr)) {
        sx_json_free(val);
        return 0;
    }
    arr->u.c.v[arr->u.c.n++] = val;
    return 1;
}

/* takes val; a key that is there already gets the new value (the old one is freed) */
int sx_json_set(SxJson *obj, const char *key, SxJson *val)
{
    if (!obj || obj->type != SX_JSON_OBJECT || !key || !val) {
        sx_json_free(val);
        return 0;
    }
    for (size_t i = 0; i < obj->u.c.n; i++)
        if (!strcmp(obj->u.c.k[i], key)) {
            if (obj->u.c.v[i] != val)
                sx_json_free(obj->u.c.v[i]);
            obj->u.c.v[i] = val;
            return 1;
        }
    char *k = strdup(key);
    if (!k || !grow(obj)) {
        free(k);
        sx_json_free(val);
        return 0;
    }
    obj->u.c.k[obj->u.c.n] = k;
    obj->u.c.v[obj->u.c.n++] = val;
    return 1;
}

/* ---- looking inside (every one of these takes NULL and says "not there") ---- */

SxJsonType sx_json_type(const SxJson *j) { return j ? j->type : SX_JSON_NONE; }
int sx_json_is(const SxJson *j, SxJsonType t) { return j && j->type == t; }

SxJson *sx_json_get(const SxJson *obj, const char *key)
{
    if (!obj || obj->type != SX_JSON_OBJECT || !key)
        return NULL;
    for (size_t i = obj->u.c.n; i-- > 0;)
        if (!strcmp(obj->u.c.k[i], key))
            return obj->u.c.v[i];
    return NULL;
}

size_t sx_json_len(const SxJson *j)
{
    return j && (j->type == SX_JSON_ARRAY || j->type == SX_JSON_OBJECT) ? j->u.c.n : 0;
}

SxJson *sx_json_at(const SxJson *j, size_t i)
{
    return j && (j->type == SX_JSON_ARRAY || j->type == SX_JSON_OBJECT) && i < j->u.c.n ? j->u.c.v[i] : NULL;
}

const char *sx_json_key_at(const SxJson *obj, size_t i)
{
    return obj && obj->type == SX_JSON_OBJECT && i < obj->u.c.n ? obj->u.c.k[i] : NULL;
}

const char *sx_json_str(const SxJson *j)
{
    return j && j->type == SX_JSON_STRING ? j->u.str.s : NULL;
}

/* never NULL: "" for anything that isn't a string (handy straight into snprintf and strcmp) */
const char *sx_json_str_or(const SxJson *j, const char *dflt)
{
    const char *s = sx_json_str(j);
    return s ? s : dflt ? dflt : "";
}

size_t sx_json_str_len(const SxJson *j)
{
    return j && j->type == SX_JSON_STRING ? j->u.str.len : 0;
}

/* a number as a whole number (a fraction is cut toward zero; too big ones are clamped);
 * true/false as 1/0; anything else dflt */
long long sx_json_int(const SxJson *j, long long dflt)
{
    if (!j)
        return dflt;
    if (j->type == SX_JSON_BOOL)
        return j->u.b;
    if (j->type != SX_JSON_NUMBER)
        return dflt;
    if (j->u.num.whole)
        return j->u.num.i;
    double d = j->u.num.d;
    if (d != d)
        return dflt;
    if (d >= 9223372036854775807.0)
        return LLONG_MAX;
    if (d <= -9223372036854775808.0)
        return LLONG_MIN;
    return (long long) d;
}

double sx_json_double(const SxJson *j, double dflt)
{
    return j && j->type == SX_JSON_NUMBER ? j->u.num.d : j && j->type == SX_JSON_BOOL ? j->u.b : dflt;
}

int sx_json_bool(const SxJson *j, int dflt)
{
    return j && j->type == SX_JSON_BOOL ? j->u.b : dflt;
}

/* ---- reading ---- */

typedef struct {
    const char *p, *end, *start;
    int depth;
    SxJsonError *err;
} Reader;

/* the C locale for numbers, made once (strtod_l: no "," from a German LC_NUMERIC) */
static locale_t c_locale(void)
{
    static locale_t c;
    if (!c)
        c = newlocale(LC_ALL_MASK, "C", (locale_t) 0);
    return c;
}

static void *fail(Reader *r, const char *why)
{
    if (r->err && !r->err->message) {
        r->err->message = why;
        r->err->offset = (size_t) (r->p - r->start);
        int line = 1, col = 1;
        for (const char *q = r->start; q < r->p; q++) {
            if (*q == '\n') {
                line++;
                col = 1;
            } else if (((unsigned char) *q & 0xC0) != 0x80) {   /* count characters, not bytes */
                col++;
            }
        }
        r->err->line = line;
        r->err->column = col;
    }
    return NULL;
}

static void skip_space(Reader *r)
{
    while (r->p < r->end && (*r->p == ' ' || *r->p == '\t' || *r->p == '\n' || *r->p == '\r'))
        r->p++;
}

static int word(Reader *r, const char *w)
{
    size_t n = strlen(w);
    if ((size_t) (r->end - r->p) < n || memcmp(r->p, w, n))
        return 0;
    r->p += n;
    return 1;
}

/* a text that grows: the size is checked before every step */
typedef struct { char *s; size_t n, cap; } Buf;

static int buf_add(Buf *b, const char *s, size_t n)
{
    if (n > SIZE_MAX - b->n - 1)
        return 0;
    if (b->n + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 32;
        while (cap < b->n + n + 1) {
            if (cap > SIZE_MAX / 2)
                return 0;
            cap *= 2;
        }
        char *t = realloc(b->s, cap);
        if (!t)
            return 0;
        b->s = t;
        b->cap = cap;
    }
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = 0;
    return 1;
}

static size_t utf8_put(unsigned cp, char *o)
{
    if (cp < 0x80) {
        o[0] = (char) cp;
        return 1;
    }
    if (cp < 0x800) {
        o[0] = (char) (0xC0 | cp >> 6);
        o[1] = (char) (0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        o[0] = (char) (0xE0 | cp >> 12);
        o[1] = (char) (0x80 | (cp >> 6 & 0x3F));
        o[2] = (char) (0x80 | (cp & 0x3F));
        return 3;
    }
    o[0] = (char) (0xF0 | cp >> 18);
    o[1] = (char) (0x80 | (cp >> 12 & 0x3F));
    o[2] = (char) (0x80 | (cp >> 6 & 0x3F));
    o[3] = (char) (0x80 | (cp & 0x3F));
    return 4;
}

/* the length of one well-formed UTF-8 character at p (no overlongs, no surrogates, nothing past
 * U+10FFFF); 0 when it's broken */
static size_t utf8_ok(const unsigned char *p, const unsigned char *end)
{
    unsigned c = p[0];
    size_t n;
    unsigned min, cp;
    if (c < 0x80)
        return 1;
    else if ((c & 0xE0) == 0xC0) { n = 2; min = 0x80; cp = c & 0x1F; }
    else if ((c & 0xF0) == 0xE0) { n = 3; min = 0x800; cp = c & 0x0F; }
    else if ((c & 0xF8) == 0xF0) { n = 4; min = 0x10000; cp = c & 0x07; }
    else return 0;
    if ((size_t) (end - p) < n)
        return 0;
    for (size_t i = 1; i < n; i++) {
        if ((p[i] & 0xC0) != 0x80)
            return 0;
        cp = cp << 6 | (p[i] & 0x3F);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
        return 0;
    return n;
}

static int hex4(const char *p, unsigned *out)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        int c = p[i], h = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                        : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (h < 0)
            return 0;
        v = v << 4 | (unsigned) h;
    }
    *out = v;
    return 1;
}

/* a string after its opening quote; the text is malloc'd into *out, its length in *len */
static int read_string(Reader *r, char **out, size_t *len)
{
    Buf b = { 0 };
    if (!buf_add(&b, "", 0))
        return fail(r, "out of memory"), 0;
    for (;;) {
        const char *run = r->p;       /* plain characters go in as one piece */
        while (r->p < r->end && *r->p != '"' && *r->p != '\\' && (unsigned char) *r->p >= 0x20) {
            size_t n = utf8_ok((const unsigned char *) r->p, (const unsigned char *) r->end);
            if (!n) {
                free(b.s);
                return fail(r, "broken UTF-8 in a string"), 0;
            }
            r->p += n;
        }
        if (r->p > run && !buf_add(&b, run, (size_t) (r->p - run))) {
            free(b.s);
            return fail(r, "out of memory"), 0;
        }
        if (r->p >= r->end) {
            free(b.s);
            return fail(r, "a string that never ends"), 0;
        }
        if (*r->p == '"') {
            r->p++;
            *out = b.s;
            *len = b.n;
            return 1;
        }
        if ((unsigned char) *r->p < 0x20) {
            free(b.s);
            return fail(r, "a control character in a string (it must be written as \\n, \\t, \\u…)"), 0;
        }
        /* a backslash */
        if (r->end - r->p < 2) {
            free(b.s);
            return fail(r, "a string that never ends"), 0;
        }
        char c = r->p[1], one[4];
        size_t n = 1;
        switch (c) {
        case '"': case '\\': case '/': one[0] = c; break;
        case 'b': one[0] = '\b'; break;
        case 'f': one[0] = '\f'; break;
        case 'n': one[0] = '\n'; break;
        case 'r': one[0] = '\r'; break;
        case 't': one[0] = '\t'; break;
        case 'u': {
            unsigned cp;
            if (r->end - r->p < 6 || !hex4(r->p + 2, &cp)) {
                free(b.s);
                return fail(r, "\\u needs four hex digits"), 0;
            }
            r->p += 4;                /* the two below make it six */
            if (cp >= 0xD800 && cp <= 0xDBFF) {          /* the first half of a pair */
                unsigned lo;
                if (r->end - r->p >= 8 && r->p[2] == '\\' && r->p[3] == 'u' && hex4(r->p + 4, &lo)
                    && lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    r->p += 6;
                } else {
                    cp = 0xFFFD;
                }
            } else if ((cp >= 0xDC00 && cp <= 0xDFFF) || cp == 0) {   /* a lone second half, a zero */
                cp = 0xFFFD;
            }
            n = utf8_put(cp, one);
            break;
        }
        default:
            free(b.s);
            return fail(r, "an unknown \\ escape in a string"), 0;
        }
        r->p += 2;
        if (!buf_add(&b, one, n)) {
            free(b.s);
            return fail(r, "out of memory"), 0;
        }
    }
}

static SxJson *read_number(Reader *r)
{
    const char *s = r->p;
    int whole = 1;
    if (r->p < r->end && *r->p == '-')
        r->p++;
    if (r->p < r->end && *r->p == '0') {
        r->p++;
    } else if (r->p < r->end && *r->p >= '1' && *r->p <= '9') {
        while (r->p < r->end && *r->p >= '0' && *r->p <= '9')
            r->p++;
    } else {
        return fail(r, "not a value (a number, a string, true, false, null, [ or {)");
    }
    if (r->p < r->end && *r->p == '.') {
        whole = 0;
        r->p++;
        if (r->p >= r->end || *r->p < '0' || *r->p > '9')
            return fail(r, "a number needs digits after its dot");
        while (r->p < r->end && *r->p >= '0' && *r->p <= '9')
            r->p++;
    }
    if (r->p < r->end && (*r->p == 'e' || *r->p == 'E')) {
        whole = 0;
        r->p++;
        if (r->p < r->end && (*r->p == '+' || *r->p == '-'))
            r->p++;
        if (r->p >= r->end || *r->p < '0' || *r->p > '9')
            return fail(r, "a number needs digits after its e");
        while (r->p < r->end && *r->p >= '0' && *r->p <= '9')
            r->p++;
    }
    /* strtod wants a zero at the end: a copy (numbers are short; a silly long one is refused) */
    size_t n = (size_t) (r->p - s);
    if (n > 400)
        return fail(r, "a number with too many digits");
    char tmp[401];
    memcpy(tmp, s, n);
    tmp[n] = 0;
    SxJson *j = node(SX_JSON_NUMBER);
    if (!j)
        return fail(r, "out of memory");
    j->u.num.d = c_locale() ? strtod_l(tmp, NULL, c_locale()) : strtod(tmp, NULL);
    if (whole) {
        errno = 0;
        long long i = strtoll(tmp, NULL, 10);
        if (errno != ERANGE) {
            j->u.num.i = i;
            j->u.num.whole = 1;
        }
    }
    return j;
}

static SxJson *read_value(Reader *r);

static SxJson *read_container(Reader *r, int object)
{
    if (++r->depth > SX_JSON_DEPTH)
        return fail(r, "nested too deep");
    r->p++;                           /* [ or { */
    SxJson *c = node(object ? SX_JSON_OBJECT : SX_JSON_ARRAY);
    if (!c)
        return fail(r, "out of memory");
    char close = object ? '}' : ']';
    skip_space(r);
    if (r->p < r->end && *r->p == close) {
        r->p++;
        r->depth--;
        return c;
    }
    for (;;) {
        char *key = NULL;
        size_t klen;
        if (object) {
            skip_space(r);
            if (r->p >= r->end || *r->p != '"') {
                sx_json_free(c);
                return fail(r, "an object's key must be a string in \"quotes\"");
            }
            r->p++;
            if (!read_string(r, &key, &klen)) {
                sx_json_free(c);
                return NULL;
            }
            skip_space(r);
            if (r->p >= r->end || *r->p != ':') {
                free(key);
                sx_json_free(c);
                return fail(r, "a : is missing after a key");
            }
            r->p++;
        }
        SxJson *v = read_value(r);
        if (!v) {
            free(key);
            sx_json_free(c);
            return NULL;
        }
        if (object) {
            /* added as it comes, not searched first (a million keys stay quick); the same key
             * twice: sx_json_get looks from the end, so the last one counts */
            if (!grow(c)) {
                free(key);
                sx_json_free(v);
                sx_json_free(c);
                return fail(r, "out of memory");
            }
            c->u.c.k[c->u.c.n] = key;
            c->u.c.v[c->u.c.n++] = v;
        } else if (!sx_json_push(c, v)) {
            sx_json_free(c);
            return fail(r, "out of memory");
        }
        skip_space(r);
        if (r->p < r->end && *r->p == ',') {
            r->p++;
            skip_space(r);
            if (r->p < r->end && *r->p == close) {
                sx_json_free(c);
                return fail(r, "a comma before the end (JSON allows none there)");
            }
            continue;
        }
        if (r->p < r->end && *r->p == close) {
            r->p++;
            r->depth--;
            return c;
        }
        sx_json_free(c);
        return fail(r, object ? "a , or } is missing" : "a , or ] is missing");
    }
}

static SxJson *read_value(Reader *r)
{
    skip_space(r);
    if (r->p >= r->end)
        return fail(r, "the text ends where a value should be");
    switch (*r->p) {
    case '{':
        return read_container(r, 1);
    case '[':
        return read_container(r, 0);
    case '"': {
        r->p++;
        char *s;
        size_t n;
        if (!read_string(r, &s, &n))
            return NULL;
        SxJson *j = node(SX_JSON_STRING);
        if (!j) {
            free(s);
            return fail(r, "out of memory");
        }
        j->u.str.s = s;
        j->u.str.len = n;
        return j;
    }
    case 't':
        if (word(r, "true"))
            return sx_json_new_bool(1);
        break;
    case 'f':
        if (word(r, "false"))
            return sx_json_new_bool(0);
        break;
    case 'n':
        if (word(r, "null"))
            return sx_json_new_null();
        break;
    default:
        return read_number(r);
    }
    return fail(r, "not a value (a number, a string, true, false, null, [ or {)");
}

/* len (size_t) -1: up to the zero byte. NULL when it isn't JSON; err (may be NULL) says why */
SxJson *sx_json_parse(const char *text, size_t len, SxJsonError *err)
{
    if (err)
        memset(err, 0, sizeof *err);
    if (!text)
        return NULL;
    if (len == (size_t) -1)
        len = strlen(text);
    Reader r = { text, text + len, text, 0, err };
    /* a UTF-8 byte order mark at the start is allowed (some Windows editors write one) */
    if (len >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3))
        r.p += 3;
    SxJson *j = read_value(&r);
    if (!j)
        return NULL;
    skip_space(&r);
    if (r.p != r.end) {
        sx_json_free(j);
        return fail(&r, *r.p ? "something after the end of the JSON" : "a zero byte in the text");
    }
    return j;
}

SxJson *sx_json_read_file(const char *path, SxJsonError *err)
{
    if (err)
        memset(err, 0, sizeof *err);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size > SX_JSON_FILE_MAX) {
        if (err)
            err->message = fd < 0 ? "can't open the file" : "not a file, or bigger than slynx reads";
        if (fd >= 0)
            close(fd);
        return NULL;
    }
    /* read to the end, not trusting st_size (the file may grow while we read; never past the limit) */
    Buf b = { 0 };
    char chunk[65536];
    ssize_t got;
    while ((got = read(fd, chunk, sizeof chunk)) != 0) {
        if (got < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (b.n + (size_t) got > SX_JSON_FILE_MAX || !buf_add(&b, chunk, (size_t) got)) {
            got = -1;
            break;
        }
    }
    close(fd);
    if (got < 0) {
        free(b.s);
        if (err)
            err->message = "can't read the file";
        return NULL;
    }
    SxJson *j = sx_json_parse(b.s ? b.s : "", b.n, err);
    free(b.s);
    return j;
}

/* ---- writing ---- */

static int put_string(Buf *b, const char *s, size_t n)
{
    static const char hex[] = "0123456789abcdef";
    if (!buf_add(b, "\"", 1))
        return 0;
    size_t run = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char) s[i];
        const char *esc = NULL;
        char u[7];
        if (c == '"') esc = "\\\"";
        else if (c == '\\') esc = "\\\\";
        else if (c == '\n') esc = "\\n";
        else if (c == '\t') esc = "\\t";
        else if (c == '\r') esc = "\\r";
        else if (c == '\b') esc = "\\b";
        else if (c == '\f') esc = "\\f";
        else if (c < 0x20 || c == 0x7F) {
            memcpy(u, "\\u00", 4);
            u[4] = hex[c >> 4];
            u[5] = hex[c & 15];
            u[6] = 0;
            esc = u;
        }
        if (!esc)
            continue;
        if ((i > run && !buf_add(b, s + run, i - run)) || !buf_add(b, esc, strlen(esc)))
            return 0;
        run = i + 1;
    }
    return (n <= run || buf_add(b, s + run, n - run)) && buf_add(b, "\"", 1);
}

static int put_indent(Buf *b, int pretty, int level)
{
    if (!pretty)
        return 1;
    if (!buf_add(b, "\n", 1))
        return 0;
    for (int i = 0; i < level; i++)
        if (!buf_add(b, "  ", 2))
            return 0;
    return 1;
}

static int put_value(Buf *b, const SxJson *j, int pretty, int level)
{
    char num[64];
    switch (j->type) {
    case SX_JSON_NULL:
        return buf_add(b, "null", 4);
    case SX_JSON_BOOL:
        return j->u.b ? buf_add(b, "true", 4) : buf_add(b, "false", 5);
    case SX_JSON_NUMBER:
        if (j->u.num.whole) {
            snprintf(num, sizeof num, "%lld", j->u.num.i);
        } else if (j->u.num.d != j->u.num.d || j->u.num.d - j->u.num.d != 0) {
            snprintf(num, sizeof num, "null");        /* NaN and infinity aren't JSON */
        } else {
            /* the shortest text that reads back as the same number (0.1, not 0.10000000000000001),
             * with a ".0" when it looks whole, so it stays a fraction number when read again */
            locale_t old = c_locale() ? uselocale(c_locale()) : (locale_t) 0;
            for (int prec = 15; prec <= 17; prec++) {
                snprintf(num, sizeof num, "%.*g", prec, j->u.num.d);
                if (strtod(num, NULL) == j->u.num.d)
                    break;
            }
            if (old)
                uselocale(old);
            if (!strpbrk(num, ".e"))
                strcat(num, ".0");
        }
        return buf_add(b, num, strlen(num));
    case SX_JSON_STRING:
        return put_string(b, j->u.str.s, j->u.str.len);
    case SX_JSON_ARRAY:
    case SX_JSON_OBJECT: {
        int obj = j->type == SX_JSON_OBJECT;
        if (!buf_add(b, obj ? "{" : "[", 1))
            return 0;
        for (size_t i = 0; i < j->u.c.n; i++) {
            if ((i && !buf_add(b, ",", 1)) || !put_indent(b, pretty, level + 1))
                return 0;
            if (obj && (!put_string(b, j->u.c.k[i], strlen(j->u.c.k[i])) || !buf_add(b, pretty ? ": " : ":", pretty ? 2 : 1)))
                return 0;
            if (!put_value(b, j->u.c.v[i], pretty, level + 1))
                return 0;
        }
        if (j->u.c.n && !put_indent(b, pretty, level))
            return 0;
        return buf_add(b, obj ? "}" : "]", 1);
    }
    default:
        return 0;
    }
}

/* malloc'd text (free it), NULL when out of memory; pretty: two spaces a level, one item a line */
char *sx_json_write(const SxJson *j, int pretty)
{
    if (!j)
        return NULL;
    Buf b = { 0 };
    if (!put_value(&b, j, pretty, 0) || (pretty && !buf_add(&b, "\n", 1))) {
        free(b.s);
        return NULL;
    }
    return b.s;
}

/* 0 written. Straight into path (as json-c did): callers that need it whole or not at all write a
 * temporary file and rename it */
int sx_json_write_file(const char *path, const SxJson *j, int pretty)
{
    char *text = sx_json_write(j, pretty);
    if (!text)
        return -1;
    FILE *f = fopen(path, "we");
    int ok = f && fputs(text, f) >= 0;
    if (f && fclose(f))
        ok = 0;
    free(text);
    return ok ? 0 : -1;
}
