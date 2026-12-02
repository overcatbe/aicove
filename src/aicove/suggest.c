/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Suggestions, as AIcove's writing.py: what a model rewrote, compared word by word with the
 * chapter (difflib's SequenceMatcher on tokens \s+ | \w+ | one other character), changes a word
 * or two apart joined; quotes and … written the chapter's way first. Kept in
 * writing/<id>/suggestions/c001.json: [{at, old, new, by, time}], at in characters as AIcove
 * writes it (bytes here, turned at reading and writing), so the files go both ways. */
#define _GNU_SOURCE
#include "suggest.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ---- UTF-8 ---- */
static unsigned cp_at(const char *s, size_t *len)
{
    const unsigned char *u = (const unsigned char *) s;
    if (u[0] < 0x80) {
        *len = 1;
        return u[0];
    }
    int n = u[0] >= 0xf0 ? 4 : u[0] >= 0xe0 ? 3 : u[0] >= 0xc0 ? 2 : 1;
    unsigned c = n == 4 ? u[0] & 7 : n == 3 ? u[0] & 15 : n == 2 ? u[0] & 31 : u[0];
    int k = 1;
    for (; k < n && (u[k] & 0xc0) == 0x80; k++)
        c = c << 6 | (u[k] & 63);
    *len = (size_t) k;
    return c;
}

static int is_space_cp(unsigned c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v' || c == 0xa0 || c == 0x2028 ||
           c == 0x2029 || (c >= 0x2000 && c <= 0x200a) || c == 0x202f || c == 0x205f || c == 0x3000;
}

static int is_word_cp(unsigned c)   /* Python's \w, near enough: letters, digits, _ */
{
    if (c < 0x80)
        return isalnum((int) c) || c == '_';
    if (is_space_cp(c))
        return 0;
    if ((c >= 0xa1 && c <= 0xbf) || c == 0xd7 || c == 0xf7)      /* Latin-1 signs: ¡ « » ¿ × ÷ … */
        return 0;
    if ((c >= 0x2000 && c <= 0x206f) || (c >= 0x2e00 && c <= 0x2e7f) || (c >= 0x3000 && c <= 0x303f))
        return 0;                       /* dashes, quotes, …, ‹ › and the like */
    if ((c >= 0x20a0 && c <= 0x20cf) || (c >= 0x2190 && c <= 0x2bff) || (c >= 0x1f000))
        return 0;                       /* currency, arrows, symbols, emoji */
    return 1;
}

static size_t chars_to_bytes(const char *s, size_t chars)
{
    size_t b = 0, l;
    for (size_t k = 0; k < chars && s[b]; k++) {
        cp_at(s + b, &l);
        b += l;
    }
    return b;
}

static size_t bytes_to_chars(const char *s, size_t bytes)
{
    size_t k = 0, l;
    for (size_t b = 0; b < bytes && s[b]; k++) {
        cp_at(s + b, &l);
        b += l;
    }
    return k;
}

/* ---- tokens ---- */
typedef struct {
    const char *s;
    size_t len;
    unsigned h;
} Tok;

static int tokens(const char *s, Tok **out)
{
    int n = 0, cap = 0;
    Tok *v = NULL;
    for (size_t i = 0; s[i];) {
        size_t l, start = i;
        unsigned c = cp_at(s + i, &l);
        int kind = is_space_cp(c) ? 0 : is_word_cp(c) ? 1 : 2;
        i += l;
        if (kind != 2)
            while (s[i]) {
                unsigned d = cp_at(s + i, &l);
                int k2 = is_space_cp(d) ? 0 : is_word_cp(d) ? 1 : 2;
                if (k2 != kind)
                    break;
                i += l;
            }
        if (n == cap) {
            Tok *t = realloc(v, sizeof *t * (size_t) (cap = cap ? cap * 2 : 256));
            if (!t)
                break;
            v = t;
        }
        unsigned h = 2166136261u;
        for (size_t k = start; k < i; k++)
            h = (h ^ (unsigned char) s[k]) * 16777619u;
        v[n++] = (Tok) { s + start, i - start, h };
    }
    *out = v;
    return n;
}

static int tok_eq(const Tok *a, const Tok *b)
{
    return a->h == b->h && a->len == b->len && !memcmp(a->s, b->s, a->len);
}

/* ---- difflib's SequenceMatcher (no junk): matching blocks, then opcodes ---- */
typedef struct {
    int i, j, k;
} Block;

typedef struct {
    const Tok *a, *b;
    int na, nb;
    int *next_same;                     /* b: the next j with the same token (-1 none), from each j */
    int *first;                         /* per a[i]: the first j in b with its token (-1 none) */
    int *j2len, *new_j2len, *touched, *new_touched;
    int nt, nnt;
} Matcher;

static void longest(Matcher *m, int alo, int ahi, int blo, int bhi, Block *best)
{
    best->i = alo;
    best->j = blo;
    best->k = 0;
    m->nt = 0;
    for (int i = alo; i < ahi; i++) {
        m->nnt = 0;
        for (int j = m->first[i]; j >= 0; j = m->next_same[j]) {
            if (j < blo)
                continue;
            if (j >= bhi)
                break;
            int k = (j > 0 ? m->j2len[j - 1] : 0) + 1;
            m->new_j2len[j] = k;
            m->new_touched[m->nnt++] = j;
            if (k > best->k) {
                best->i = i - k + 1;
                best->j = j - k + 1;
                best->k = k;
            }
        }
        for (int t = 0; t < m->nt; t++)     /* j2len = newj2len */
            m->j2len[m->touched[t]] = 0;
        for (int t = 0; t < m->nnt; t++) {
            m->j2len[m->new_touched[t]] = m->new_j2len[m->new_touched[t]];
            m->new_j2len[m->new_touched[t]] = 0;
            m->touched[t] = m->new_touched[t];
        }
        m->nt = m->nnt;
    }
    for (int t = 0; t < m->nt; t++)
        m->j2len[m->touched[t]] = 0;
    m->nt = 0;
}

static int cmp_block(const void *x, const void *y)
{
    const Block *a = x, *b = y;
    return a->i != b->i ? a->i - b->i : a->j - b->j;
}

/* the matching blocks, in order, joined where they touch, ending with (na, nb, 0) */
static int blocks(const Tok *a, int na, const Tok *b, int nb, Block **out)
{
    Matcher m = { a, b, na, nb, NULL, NULL, NULL, NULL, NULL, NULL, 0, 0 };
    m.next_same = malloc(sizeof(int) * (size_t) (nb + 1));
    m.first = malloc(sizeof(int) * (size_t) (na + 1));
    m.j2len = calloc((size_t) nb + 1, sizeof(int));
    m.new_j2len = calloc((size_t) nb + 1, sizeof(int));
    m.touched = malloc(sizeof(int) * (size_t) (nb + 1));
    m.new_touched = malloc(sizeof(int) * (size_t) (nb + 1));
    Block *v = NULL;
    int n = 0;
    if (!m.next_same || !m.first || !m.j2len || !m.new_j2len || !m.touched || !m.new_touched)
        goto done;
    int buckets = 1;
    while (buckets < nb * 2 + 16)
        buckets <<= 1;
    /* the distinct tokens of b, by bucket: each j's next with the same token, each a[i]'s first */
    {
        int *last = malloc(sizeof(int) * (size_t) buckets), *lastj = malloc(sizeof(int) * (size_t) (nb + 1));
        if (!last || !lastj) {
            free(last);
            free(lastj);
            goto done;
        }
        /* first[j-token] per distinct token: a list of distinct tokens per bucket */
        for (int k = 0; k < buckets; k++)
            last[k] = -1;
        int *distinct_first = malloc(sizeof(int) * (size_t) (nb + 1)), *distinct_last = malloc(sizeof(int) * (size_t) (nb + 1)),
            *bucket_next = malloc(sizeof(int) * (size_t) (nb + 1));
        int nd = 0;
        if (!distinct_first || !distinct_last || !bucket_next) {
            free(last);
            free(lastj);
            free(distinct_first);
            free(distinct_last);
            free(bucket_next);
            goto done;
        }
        for (int j = 0; j < nb; j++) {
            int bk = (int) (b[j].h & (unsigned) (buckets - 1)), d = last[bk];
            while (d >= 0 && !tok_eq(&b[distinct_first[d]], &b[j]))
                d = bucket_next[d];
            m.next_same[j] = -1;
            if (d < 0) {                    /* a token not seen yet */
                d = nd++;
                distinct_first[d] = distinct_last[d] = j;
                bucket_next[d] = last[bk];
                last[bk] = d;
            } else {
                m.next_same[distinct_last[d]] = j;
                distinct_last[d] = j;
            }
        }
        for (int i = 0; i < na; i++) {      /* each a[i]: where its token first is in b */
            int bk = (int) (a[i].h & (unsigned) (buckets - 1)), d = last[bk];
            while (d >= 0 && !tok_eq(&b[distinct_first[d]], &a[i]))
                d = bucket_next[d];
            m.first[i] = d >= 0 ? distinct_first[d] : -1;
        }
        free(last);
        free(lastj);
        free(distinct_first);
        free(distinct_last);
        free(bucket_next);
    }
    /* the queue of ranges, as difflib */
    {
        int qcap = 64, qn = 0, cap = 0;
        int (*q)[4] = malloc(sizeof *q * (size_t) qcap);
        if (!q)
            goto done;
        q[qn][0] = 0, q[qn][1] = na, q[qn][2] = 0, q[qn][3] = nb, qn++;
        while (qn) {
            qn--;
            int alo = q[qn][0], ahi = q[qn][1], blo = q[qn][2], bhi = q[qn][3];
            Block x;
            longest(&m, alo, ahi, blo, bhi, &x);
            if (!x.k)
                continue;
            if (n == cap) {
                Block *t = realloc(v, sizeof *t * (size_t) (cap = cap ? cap * 2 : 64));
                if (!t)
                    break;
                v = t;
            }
            v[n++] = x;
            if (qn + 2 > qcap) {
                int (*t)[4] = realloc(q, sizeof *q * (size_t) (qcap *= 2));
                if (!t)
                    break;
                q = t;
            }
            if (alo < x.i && blo < x.j)
                q[qn][0] = alo, q[qn][1] = x.i, q[qn][2] = blo, q[qn][3] = x.j, qn++;
            if (x.i + x.k < ahi && x.j + x.k < bhi)
                q[qn][0] = x.i + x.k, q[qn][1] = ahi, q[qn][2] = x.j + x.k, q[qn][3] = bhi, qn++;
        }
        free(q);
    }
    if (n)
        qsort(v, (size_t) n, sizeof *v, cmp_block);
    {                                       /* touching blocks joined */
        int k = 0;
        for (int t = 0; t < n; t++) {
            if (k && v[k - 1].i + v[k - 1].k == v[t].i && v[k - 1].j + v[k - 1].k == v[t].j)
                v[k - 1].k += v[t].k;
            else
                v[k++] = v[t];
        }
        n = k;
        Block *t = realloc(v, sizeof *t * (size_t) (n + 1));
        if (t)
            v = t;
        if (v)
            v[n] = (Block) { na, nb, 0 };
    }
done:
    free(m.next_same);
    free(m.first);
    free(m.j2len);
    free(m.new_j2len);
    free(m.touched);
    free(m.new_touched);
    *out = v;
    return v ? n + 1 : 0;
}

typedef struct {
    int tag;                            /* 0 equal, 1 replace (or insert/delete) */
    int i1, i2, j1, j2;
} Op;

static int opcodes(const Tok *a, int na, const Tok *b, int nb, Op **out)
{
    Block *bl;
    int nbl = blocks(a, na, b, nb, &bl);
    Op *v = malloc(sizeof *v * (size_t) (2 * nbl + 2));
    int n = 0, i = 0, j = 0;
    for (int t = 0; v && t < nbl; t++) {
        if (i < bl[t].i || j < bl[t].j)
            v[n++] = (Op) { 1, i, bl[t].i, j, bl[t].j };
        i = bl[t].i + bl[t].k;
        j = bl[t].j + bl[t].k;
        if (bl[t].k)
            v[n++] = (Op) { 0, bl[t].i, i, bl[t].j, j };
    }
    free(bl);
    *out = v;
    return n;
}

/* ---- same typography ---- */
static int has(const char *s, const char *what)
{
    return strstr(s, what) != NULL;
}

/* straight quotes as curly ones: opening after a space or ([{—–-“‘ (or at the start) */
static char *curly(const char *text, char straight, const char *opening, const char *closing)
{
    size_t n = strlen(text);
    char *o = malloc(n * 3 + 1), *p = o;
    if (!o)
        return strdup(text);
    const char *prev = NULL;            /* the character before (its start) */
    for (size_t i = 0; i < n;) {
        size_t l;
        cp_at(text + i, &l);
        if (text[i] == straight) {
            int open = 1;
            if (prev) {
                size_t pl;
                unsigned pc = cp_at(prev, &pl);
                open = is_space_cp(pc) || pc == '(' || pc == '[' || pc == '{' || pc == 0x2014 || pc == 0x2013 ||
                       pc == '-' || pc == 0x201c || pc == 0x2018;
            }
            const char *q = open ? opening : closing;
            memcpy(p, q, strlen(q));
            p += strlen(q);
        } else {
            memcpy(p, text + i, l);
            p += l;
        }
        prev = text + i;
        i += l;
    }
    *p = 0;
    return o;
}

char *sug_typography(const char *old, const char *new_)
{
    char *s = strdup(new_ ? new_ : "");
    if (!s)
        return NULL;
    if ((has(old, "“") || has(old, "”")) && !strchr(old, '"')) {
        char *t = curly(s, '"', "“", "”");
        free(s);
        s = t;
    }
    if ((has(old, "’") || has(old, "‘")) && !strchr(old, '\'')) {
        char *t = curly(s, '\'', has(old, "‘") ? "‘" : "’", "’");
        free(s);
        s = t;
    }
    if (has(old, "…") && !has(old, "...")) {
        size_t n = strlen(s);
        char *o = malloc(n + 1), *p = o;
        if (o) {
            for (size_t i = 0; i < n;) {
                if (!strncmp(s + i, "...", 3)) {
                    memcpy(p, "…", strlen("…"));
                    p += strlen("…");
                    i += 3;
                } else {
                    *p++ = s[i++];
                }
            }
            *p = 0;
            free(s);
            s = o;
        }
    }
    return s;
}

/* "\n\s*\n" → "\n" */
static void collapse_blank(char *s)
{
    char *w = s;
    for (char *r = s; *r;) {
        if (*r == '\n') {
            char *q = r + 1;
            while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\f' || *q == '\v')
                q++;
            if (*q == '\n') {               /* a blank line: the newlines and spaces up to the last one */
                char *z = q;
                for (;;) {
                    char *y = z + 1;
                    while (*y == ' ' || *y == '\t' || *y == '\r' || *y == '\f' || *y == '\v')
                        y++;
                    if (*y == '\n')
                        z = y;
                    else
                        break;
                }
                *w++ = '\n';
                r = z + 1;
                /* \s* after the last newline belongs to it in Python's \n\s*\n only up to that \n */
                continue;
            }
        }
        *w++ = *r++;
    }
    *w = 0;
}

static int has_blank_line(const char *s)
{
    while (isspace((unsigned char) *s))
        s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char) s[n - 1]))
        n--;
    for (size_t i = 0; i + 1 < n; i++)
        if (s[i] == '\n' && s[i + 1] == '\n')
            return 1;
    return 0;
}

int sug_diff(const char *old, const char *new_, size_t at, const char *by, Sug **out)
{
    *out = NULL;
    char *nw = sug_typography(old, new_);
    if (!nw)
        return 0;
    if (!has_blank_line(old))
        collapse_blank(nw);
    Tok *a, *b;
    int na = tokens(old, &a), nb = tokens(nw, &b);
    Op *ops;
    int no = opcodes(a, na, b, nb, &ops);
    /* changes with only a word or two (or a space) between them become one */
    Op *mg = malloc(sizeof *mg * (size_t) (no + 1));
    int nm = 0;
    for (int k = 0; mg && k < no; k++) {
        Op op = ops[k];
        if (op.tag && nm && mg[nm - 1].tag) {
            Op prev = mg[--nm];
            mg[nm++] = (Op) { 1, prev.i1, op.i2, prev.j1, op.j2 };
        } else if (op.tag && nm >= 2 && !mg[nm - 1].tag && mg[nm - 1].i2 - mg[nm - 1].i1 <= 3 && mg[nm - 2].tag) {
            int nl = 0;
            for (int t = mg[nm - 1].i1; t < mg[nm - 1].i2; t++)
                nl |= memchr(a[t].s, '\n', a[t].len) != NULL;
            if (nl) {
                mg[nm++] = op;
                continue;
            }
            nm--;
            Op prev = mg[--nm];
            mg[nm++] = (Op) { 1, prev.i1, op.i2, prev.j1, op.j2 };
        } else {
            mg[nm++] = op;
        }
    }
    Sug *v = calloc((size_t) (nm ? nm : 1), sizeof *v);
    int n = 0;
    double now = (double) time(NULL);
    size_t *starts = malloc(sizeof(size_t) * (size_t) (na + 1));
    if (starts) {
        starts[0] = 0;
        for (int t = 0; t < na; t++)
            starts[t + 1] = starts[t] + a[t].len;
    }
    for (int k = 0; v && starts && k < nm; k++) {
        if (!mg[k].tag)
            continue;
        size_t os = starts[mg[k].i1], oe = starts[mg[k].i2];
        size_t ns = mg[k].j1 < nb ? (size_t) (b[mg[k].j1].s - nw) : strlen(nw);
        size_t ne = mg[k].j2 < nb ? (size_t) (b[mg[k].j2].s - nw) : strlen(nw);
        if (mg[k].j2 > mg[k].j1)
            ne = (size_t) (b[mg[k].j2 - 1].s - nw) + b[mg[k].j2 - 1].len;
        else
            ne = ns;
        v[n].at = at + os;
        v[n].old = strndup(old + os, oe - os);
        v[n].new_ = strndup(nw + ns, ne - ns);
        snprintf(v[n].by, sizeof v[n].by, "%s", by ? by : "");
        v[n].time = now;
        n++;
    }
    free(starts);
    free(mg);
    free(ops);
    free(a);
    free(b);
    free(nw);
    *out = v;
    return n;
}

/* ---- matching passage: difflib's ratio on characters ---- */
static double ratio_chars(const char *x, size_t nx, const char *y, size_t ny, double floor_)
{
    /* quick ratio first: the characters both have, counted */
    int cx[256] = { 0 };
    for (size_t i = 0; i < nx; i++)
        cx[(unsigned char) x[i]]++;
    size_t inter = 0;
    int cy[256] = { 0 };
    for (size_t i = 0; i < ny; i++) {
        unsigned char c = (unsigned char) y[i];
        if (cy[c] < cx[c])
            inter++;
        cy[c]++;
    }
    double quick = nx + ny ? 2.0 * (double) inter / (double) (nx + ny) : 1.0;
    if (quick <= floor_)
        return 0;
    /* the real one: single characters as tokens */
    Tok *a = malloc(sizeof *a * (nx + 1)), *b = malloc(sizeof *b * (ny + 1));
    if (!a || !b) {
        free(a);
        free(b);
        return 0;
    }
    for (size_t i = 0; i < nx; i++)
        a[i] = (Tok) { x + i, 1, (unsigned char) x[i] };
    for (size_t i = 0; i < ny; i++)
        b[i] = (Tok) { y + i, 1, (unsigned char) y[i] };
    Block *bl;
    int nbl = blocks(a, (int) nx, b, (int) ny, &bl);
    size_t matches = 0;
    for (int t = 0; t < nbl; t++)
        matches += (size_t) bl[t].k;
    free(bl);
    free(a);
    free(b);
    return nx + ny ? 2.0 * (double) matches / (double) (nx + ny) : 1.0;
}

int sug_matching(const char *text, const char *new_, size_t *start, size_t *end)
{
    /* the paragraphs (lines with something in them) */
    size_t cap = 64, np = 0;
    size_t (*pa)[2] = malloc(sizeof *pa * cap);
    for (size_t i = 0; pa && text[i];) {
        size_t s = i;
        while (text[i] && text[i] != '\n')
            i++;
        int any = 0;
        for (size_t k = s; k < i; k++)
            any |= !isspace((unsigned char) text[k]);
        if (any && i > s) {
            if (np == cap) {
                size_t (*t)[2] = realloc(pa, sizeof *pa * (cap *= 2));
                if (!t)
                    break;
                pa = t;
            }
            pa[np][0] = s;
            pa[np][1] = i;
            np++;
        }
        if (text[i])
            i++;
    }
    int k = 0;
    for (const char *l = new_; *l;) {
        const char *e = strchr(l, '\n');
        size_t n = e ? (size_t) (e - l) : strlen(l);
        for (size_t q = 0; q < n; q++)
            if (!isspace((unsigned char) l[q])) {
                k++;
                break;
            }
        if (!e)
            break;
        l = e + 1;
    }
    if (k < 1)
        k = 1;
    double best = 0;
    int found = 0;
    size_t nlen = strlen(new_);
    int sizes[3] = { k > 1 ? k - 1 : 1, k, k + 1 };
    for (int si = 0; pa && si < 3; si++) {
        size_t size = (size_t) sizes[si] < np ? (size_t) sizes[si] : np;
        if (!size || (si && sizes[si] == sizes[si - 1]) || (si == 2 && (size_t) sizes[1] >= np && (size_t) sizes[0] >= np))
            continue;
        for (size_t i = 0; i + size <= np; i++) {
            size_t s = pa[i][0], e = pa[i + size - 1][1];
            double r = ratio_chars(text + s, e - s, new_, nlen, best);
            if (r > best) {
                best = r;
                *start = s;
                *end = e;
                found = 1;
            }
        }
    }
    free(pa);
    return found && best >= 0.6;
}

/* ---- where it is now ---- */
long sug_locate(const char *text, const Sug *s)
{
    size_t tl = strlen(text), ol = strlen(s->old);
    if (s->at <= tl && !strncmp(text + s->at, s->old, ol))
        return (long) s->at;
    if (!ol)
        return -1;
    long best = -1;
    size_t bestd = (size_t) -1;
    for (const char *p = strstr(text, s->old); p; p = strstr(p + 1, s->old)) {
        size_t at = (size_t) (p - text), d = at > s->at ? at - s->at : s->at - at;
        if (d < bestd) {
            bestd = d;
            best = (long) at;
        }
    }
    if (best < 0)
        return -1;
    return bytes_to_chars(s->old, ol) >= 12 || bestd < 400 ? best : -1;
}

/* ---- the file ---- */
static void sug_path(const WrProject *p, const char *file, char *out, size_t n)
{
    char dir[1100];
    wr_folder(p->id, dir, sizeof dir);
    snprintf(out, n, "%s/suggestions/%.*s.json", dir, (int) (strlen(file) > 3 ? strlen(file) - 3 : 0), file);
}

int sug_load(const WrProject *p, const char *file, const char *text, Sug **out)
{
    char path[1300];
    sug_path(p, file, path, sizeof path);
    SxJson *a = sx_json_read_file(path, NULL);
    int n = 0;
    Sug *v = calloc(sx_json_len(a) + 1, sizeof *v);
    for (size_t i = 0; v && i < sx_json_len(a); i++) {
        SxJson *s = sx_json_at(a, i);
        const char *old = sx_json_str(sx_json_get(s, "old")), *nw = sx_json_str(sx_json_get(s, "new"));
        long long at = sx_json_int(sx_json_get(s, "at"), -1);
        if (!old || !nw || at < 0)
            continue;
        v[n].at = chars_to_bytes(text, (size_t) at);
        v[n].old = strdup(old);
        v[n].new_ = strdup(nw);
        snprintf(v[n].by, sizeof v[n].by, "%s", sx_json_str_or(sx_json_get(s, "by"), ""));
        v[n].time = sx_json_double(sx_json_get(s, "time"), 0);
        n++;
    }
    sx_json_free(a);
    *out = v;
    return n;
}

int sug_save(const WrProject *p, const char *file, const char *text, const Sug *s, int n)
{
    char path[1300];
    sug_path(p, file, path, sizeof path);
    if (!n) {
        unlink(path);
        return 0;
    }
    if (sx_mkdirs_for(path, 0755))
        return -1;
    SxJson *a = sx_json_new_array();
    for (int i = 0; i < n; i++) {
        SxJson *o = sx_json_new_object();
        sx_json_set(o, "at", sx_json_new_int((long long) bytes_to_chars(text, s[i].at)));
        sx_json_set(o, "old", sx_json_new_string(s[i].old));
        sx_json_set(o, "new", sx_json_new_string(s[i].new_));
        sx_json_set(o, "by", sx_json_new_string(s[i].by));
        sx_json_set(o, "time", sx_json_new_double(s[i].time));
        sx_json_push(a, o);
    }
    char tmp[1400];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int err = sx_json_write_file(tmp, a, 1) || rename(tmp, path);
    sx_json_free(a);
    if (err)
        unlink(tmp);
    return err ? -1 : 0;
}

void sug_free(Sug *s, int n)
{
    for (int i = 0; s && i < n; i++) {
        free(s[i].old);
        free(s[i].new_);
    }
    free(s);
}

/* ---- the answer's <rewrite> block (REWRITE: <rewrite>\s*(.*?)\s*(?:</rewrite>|$)) ---- */
static const char *rewrite_span(const char *answer, const char **end)
{
    const char *s = strstr(answer, "<rewrite>");
    if (!s)
        return NULL;
    const char *e = strstr(s, "</rewrite>");
    *end = e ? e + strlen("</rewrite>") : answer + strlen(answer);
    return s;
}

char *sug_rewrite_in(const char *answer)
{
    const char *end, *s = rewrite_span(answer, &end);
    if (!s)
        return NULL;
    const char *a = s + strlen("<rewrite>"), *z = strstr(a, "</rewrite>");
    if (!z)
        z = a + strlen(a);
    char *t = strndup(a, (size_t) (z - a));
    if (!t)
        return NULL;
    sx_trim(t);
    /* a code fence around it: away (^```\w*\n … \n```$) */
    if (!strncmp(t, "```", 3)) {
        char *nl = strchr(t, '\n');
        if (nl)
            memmove(t, nl + 1, strlen(nl + 1) + 1);
    }
    size_t l = strlen(t);
    if (l >= 4 && !strcmp(t + l - 4, "\n```"))
        t[l - 4] = 0;
    sx_trim(t);
    return t;
}

char *sug_without_rewrite(const char *answer, const char *note)
{
    const char *end, *s = rewrite_span(answer, &end);
    if (!s)
        return strdup(answer);
    char *out = NULL;
    if (asprintf(&out, "%.*s%s%s", (int) (s - answer), answer, note, end) < 0)
        return strdup(answer);
    sx_trim(out);
    return out;
}

/* ---- passages of about 600 words ---- */
int sug_parts(const char *text, size_t from, size_t to, size_t **starts, size_t **lens)
{
    size_t n = strlen(text);
    if (to > n)
        to = n;
    /* the title line: \s*#{1,6}\s[^\n]*\n at the start */
    size_t t = 0;
    while (t < n && isspace((unsigned char) text[t]) && text[t] != '\n')
        t++;
    size_t h = t;
    while (h < n && text[h] == '#' && h - t < 6)
        h++;
    if (h > t && h < n && isspace((unsigned char) text[h])) {
        const char *nl = strchr(text + h, '\n');
        if (nl && (size_t) (nl - text) + 1 > from)
            from = (size_t) (nl - text) + 1;
    }
    int cap = 8, k = 0;
    *starts = malloc(sizeof(size_t) * (size_t) cap);
    *lens = malloc(sizeof(size_t) * (size_t) cap);
    long begin = -1;
    int count = 0;
    for (size_t i = from; i < to && *starts && *lens;) {
        if (text[i] == '\n') {
            i++;
            continue;
        }
        size_t s = i;
        while (i < to && text[i] != '\n')
            i++;
        if (begin < 0)
            begin = (long) s;
        char *line = strndup(text + s, i - s);
        count += line ? wr_words(line) : 0;
        free(line);
        if (count >= 600) {
            if (k == cap) {
                *starts = realloc(*starts, sizeof(size_t) * (size_t) (cap *= 2));
                *lens = realloc(*lens, sizeof(size_t) * (size_t) cap);
            }
            (*starts)[k] = (size_t) begin;
            (*lens)[k++] = i - (size_t) begin;
            begin = -1;
            count = 0;
        }
    }
    if (begin >= 0 && *starts && *lens) {
        size_t stop = to;
        while (stop > (size_t) begin && isspace((unsigned char) text[stop - 1]))
            stop--;
        if (stop > (size_t) begin) {
            if (k == cap) {
                *starts = realloc(*starts, sizeof(size_t) * (size_t) (cap *= 2));
                *lens = realloc(*lens, sizeof(size_t) * (size_t) cap);
            }
            (*starts)[k] = (size_t) begin;
            (*lens)[k++] = stop - (size_t) begin;
        }
    }
    return k;
}
