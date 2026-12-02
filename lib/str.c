/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Small things done with text, once for every slynx program (before: five trims, five URI
 * decoders, a hand-made "contains" in slynxsys and in the fold list, each a little different):
 *
 *   sx_trim(s)                  spaces, tabs and line ends off both ends, in place; s back
 *   sx_pct_decode(s, out, n)    "%20" → " " (a trash file's Path=, a URI's path)
 *   sx_uri_path(uri, out, n)    file:///a%20b, file://localhost/… or file://<this machine>/… →
 *                               "/a b"; a plain /path as it is; 0 when it isn't a local file
 *                               (another machine's file:// never becomes a path here)
 *   sx_fold_prefix(s, pre)      s starts with pre, case alike in every script (ä, Σ …), not only
 *   sx_fold_contains(s, part)   A to Z; the same anywhere in s. What every search box uses */
#define _GNU_SOURCE
#include "slynx.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>

char *sx_trim(char *s)
{
    char *p = s;
    while (isspace((unsigned char) *p))
        p++;
    size_t n = strlen(p);
    while (n && isspace((unsigned char) p[n - 1]))
        n--;
    memmove(s, p, n);
    s[n] = 0;
    return s;
}

static int hexval(int c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

void sx_pct_decode(const char *s, char *out, size_t n)
{
    size_t o = 0;
    for (; *s && o + 1 < n; s++) {
        int h, l;
        if (*s == '%' && (h = hexval(s[1])) >= 0 && (l = hexval(s[2])) >= 0) {
            out[o++] = (char) (h * 16 + l);
            s += 2;
        } else {
            out[o++] = *s;
        }
    }
    if (n)
        out[o] = 0;
}

int sx_uri_path(const char *uri, char *out, size_t n)
{
    if (uri[0] == '/') {
        snprintf(out, n, "%s", uri);
        return 1;
    }
    if (strncmp(uri, "file://", 7))
        return 0;
    const char *p = uri + 7;
    if (*p != '/') {                    /* file://host/path: only this machine's (or localhost) is ours */
        const char *slash = strchr(p, '/');
        if (!slash)
            return 0;
        char host[256] = "", here[256] = "";
        snprintf(host, sizeof host, "%.*s", (int) (slash - p), p);
        gethostname(here, sizeof here - 1);
        size_t short_len = strcspn(here, ".");  /* "wizard" for "wizard.wizard" too */
        int ours = !strcasecmp(host, "localhost") || !strcasecmp(host, here) ||
                   (strlen(host) == short_len && !strncasecmp(host, here, short_len));
        if (!ours)
            return 0;                   /* another machine's file: not a path here */
        p = slash;
    }
    sx_pct_decode(p, out, n);
    return *out == '/';
}

/* the next character of s, folded to lower case; *s moves on (a broken byte counts as itself) */
static wint_t next_folded(const char **s)
{
    mbstate_t st;
    memset(&st, 0, sizeof st);
    wchar_t wc;
    size_t k = mbrtowc(&wc, *s, MB_CUR_MAX, &st);
    if (k == (size_t) -1 || k == (size_t) -2 || k == 0) {
        wc = (unsigned char) **s;
        k = 1;
    }
    *s += k;
    return towlower((wint_t) wc);
}

int sx_fold_prefix(const char *s, const char *pre)
{
    while (*pre) {
        if (!*s || next_folded(&s) != next_folded(&pre))
            return 0;
    }
    return 1;
}

int sx_fold_contains(const char *s, const char *part)
{
    if (!part || !*part)
        return 1;
    if (!s)
        return 0;
    for (const char *h = s; *h;) {
        if (sx_fold_prefix(h, part))
            return 1;
        next_folded(&h);
    }
    return 0;
}
