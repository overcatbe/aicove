/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* JSON, slynx's own (json.c). A header of its own, without X: slynx-roothelper (root, no toolkit)
 * builds json.c in directly; everything else gets it through slynx.h */
#ifndef SLYNX_JSON_H
#define SLYNX_JSON_H
#include <stddef.h>

/* Every getter takes NULL and says "not there", so
 * sx_json_str(sx_json_get(sx_json_get(o, "a"), "b")) is safe all the way down */
typedef struct SxJson SxJson;
typedef enum { SX_JSON_NONE, SX_JSON_NULL, SX_JSON_BOOL, SX_JSON_NUMBER, SX_JSON_STRING, SX_JSON_ARRAY,
               SX_JSON_OBJECT } SxJsonType;
typedef struct { const char *message; size_t offset; int line, column; } SxJsonError;   /* message NULL: fine */
#define SX_JSON_DEPTH 64                         /* levels of [ and { */
#define SX_JSON_FILE_MAX (64L * 1024 * 1024)      /* bytes sx_json_read_file reads */
SxJson *sx_json_parse(const char *text, size_t len, SxJsonError *err);   /* len (size_t) -1: to the 0 */
SxJson *sx_json_read_file(const char *path, SxJsonError *err);
void sx_json_free(SxJson *j);
SxJsonType sx_json_type(const SxJson *j);
int sx_json_is(const SxJson *j, SxJsonType t);
SxJson *sx_json_get(const SxJson *obj, const char *key);       /* NULL: not there */
size_t sx_json_len(const SxJson *j);                           /* items of an array or object */
SxJson *sx_json_at(const SxJson *j, size_t i);                 /* the i-th item (an object's value) */
const char *sx_json_key_at(const SxJson *obj, size_t i);       /* the i-th key */
const char *sx_json_str(const SxJson *j);                      /* NULL: not a string */
const char *sx_json_str_or(const SxJson *j, const char *dflt); /* never NULL ("" when dflt is) */
size_t sx_json_str_len(const SxJson *j);
long long sx_json_int(const SxJson *j, long long dflt);        /* whole number; true 1, false 0 */
double sx_json_double(const SxJson *j, double dflt);
int sx_json_bool(const SxJson *j, int dflt);
SxJson *sx_json_new_object(void);
SxJson *sx_json_new_array(void);
SxJson *sx_json_new_null(void);
SxJson *sx_json_new_bool(int b);
SxJson *sx_json_new_int(long long i);
SxJson *sx_json_new_double(double d);
SxJson *sx_json_new_string(const char *s);
SxJson *sx_json_new_string_n(const char *s, size_t n);
int sx_json_set(SxJson *obj, const char *key, SxJson *val);    /* takes val; replaces; 1 done */
int sx_json_push(SxJson *arr, SxJson *val);                    /* takes val; 1 done */
char *sx_json_write(const SxJson *j, int pretty);              /* malloc'd */
int sx_json_write_file(const char *path, const SxJson *j, int pretty);   /* 0 written */

#endif
