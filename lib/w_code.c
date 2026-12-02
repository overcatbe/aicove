/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A code editor: the text of a file, in a monospace font, with line numbers, a cursor and a
 * selection, the usual keys, undo, the clipboard, and colours for the language (slynxedit).
 *
 *   the text      an array of lines (UTF-8, without their "\n"); the cursor and the selection's other
 *                 end are (line, byte), always at the start of a character
 *   columns       a tab goes to the next multiple of the tab width; the cursor keeps the column it
 *                 wants when going up and down through shorter lines
 *   keys          arrows, Home (the first non-blank, then the very start) / End, PgUp / PgDn,
 *                 Ctrl+Home / End, Ctrl+Left / Right by word, Shift with any of them selects;
 *                 Backspace, Delete, Enter keeps the indentation, Tab / Shift+Tab indent or unindent
 *                 (a whole selection too), Ctrl+A, Ctrl+C / X / V, Ctrl+Z, Ctrl+Y or Ctrl+Shift+Z
 *   mouse         a click places the cursor (with Shift: selects up to it), dragging selects, a double
 *                 click a word, a triple click the line; the wheel scrolls; a longer text than shown has
 *                 a bar on the right: its thumb dragged scrolls, a click beside it jumps there
 *   lines         Ctrl+/ comments them in or out (the language's own marks), Ctrl+D doubles them,
 *                 Alt+↑ / Alt+↓ move them; Enter after { ( [ (or : in Python) goes one step in, a } typed
 *                 on an empty line goes one step out; the bracket matching the one at the cursor is marked
 *   undo          every change is an insert or a delete; typing in a row is one step
 *   colours       a small tokenizer per language (by the file's name): keywords, types, strings,
 *                 comments (also over several lines), numbers, the preprocessor, tags; the colours
 *                 come from the theme (keywords the accent, strings "ok", comments the quiet colour …)
 *
 * It tells (on_change) after every change. */
#define _GNU_SOURCE
#include "slynx.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <X11/keysym.h>

enum { T_TEXT, T_KEYWORD, T_TYPE, T_STRING, T_COMMENT, T_NUMBER, T_PREPROC, T_TAG };
enum { L_NONE, L_C, L_SHELL, L_PYTHON, L_PHP, L_JS, L_CSS, L_HTML, L_LUA, L_MARKDOWN, L_JSON, L_CONF, L_DIFF,
       L_PERL, L_YAML, L_SQL, L_RUST, L_GO };

typedef struct {
    int insert;                     /* 1 inserted, 0 deleted */
    int line, col;                  /* where */
    char *text;
    int group;                      /* steps with the same number are undone together */
} Op;

typedef struct {
    SxWidget base;
    char **line;
    int *len, *cap, n, max;
    int cl, cc;                     /* the cursor: line, byte */
    int al, ac;                     /* the selection's other end (= the cursor: none) */
    int mid_l, mid_c;               /* where a middle click pastes (once the selection's text came) */
    int want;                       /* the column up / down keeps */
    int top, left;                  /* the first line shown; pixels scrolled sideways */
    XftFont *font;
    int cw, lh;                     /* a character's width, a line's height */
    int tab, spaces;                /* tab width; Tab inserts spaces */
    int lang;
    unsigned char *state;           /* per line: in a comment / string at its start (a cache) */
    int state_ok;                   /* lines below this need it worked out again */
    Op *undo, *redo;
    int n_undo, cap_undo, n_redo, cap_redo, group, last_kind;
    int modified;
    int saved_at;                   /* n_undo when it was saved (or read); -1: that state can't come back */
    int sb_drag, sb_grab;           /* the scroll bar's thumb held, where on it */
    struct timeval last_click;
    int clicks;
    int show_ws;                    /* spaces as ·, tabs as → (quiet) */
    int wrap;                       /* long lines go on in the next row (no sideways scrolling) */
    int top_row;                    /* wrapping: the view starts this many rows down into line top */
    int zoom;                       /* points more (or less) than the theme's font-mono */
    SxCodeMark *marks;              /* sx_code_marks: ranges shown otherwise, moved with every edit */
    int n_marks, cap_marks, cur_mark;
} Code;

#define MK_BASE 200                 /* a byte's kind from MK_BASE on: a mark's (kind | 8: the current one) */

/* a place (line, byte) as a byte in the whole text */
static size_t off_of(Code *c, int l, int col)
{
    size_t o = 0;
    for (int i = 0; i < l && i < c->n; i++)
        o += (size_t) c->len[i] + 1;
    return o + (size_t) col;
}

/* ---- the lines ---- */
static void reserve(Code *c, int lines)
{
    if (lines <= c->max)
        return;
    int m = c->max ? c->max : 64;
    while (m < lines)
        m *= 2;
    c->line = realloc(c->line, sizeof *c->line * (size_t) m);
    c->len = realloc(c->len, sizeof *c->len * (size_t) m);
    c->cap = realloc(c->cap, sizeof *c->cap * (size_t) m);
    c->state = realloc(c->state, (size_t) m);
    c->max = m;
}

static void line_room(Code *c, int l, int need)
{
    if (need + 1 <= c->cap[l])
        return;
    int m = c->cap[l] ? c->cap[l] : 16;
    while (m < need + 1)
        m *= 2;
    c->line[l] = realloc(c->line[l], (size_t) m);
    c->cap[l] = m;
}

static void set_line(Code *c, int l, const char *s, int n)
{
    line_room(c, l, n);
    memcpy(c->line[l], s, (size_t) n);
    c->line[l][n] = 0;
    c->len[l] = n;
}

static void insert_lines(Code *c, int at, int count)
{
    reserve(c, c->n + count);
    memmove(&c->line[at + count], &c->line[at], sizeof *c->line * (size_t) (c->n - at));
    memmove(&c->len[at + count], &c->len[at], sizeof *c->len * (size_t) (c->n - at));
    memmove(&c->cap[at + count], &c->cap[at], sizeof *c->cap * (size_t) (c->n - at));
    for (int i = 0; i < count; i++) {
        c->line[at + i] = NULL;
        c->cap[at + i] = 0;
        c->len[at + i] = 0;
        line_room(c, at + i, 0);
        c->line[at + i][0] = 0;
    }
    c->n += count;
}

static void remove_lines(Code *c, int at, int count)
{
    for (int i = 0; i < count; i++)
        free(c->line[at + i]);
    memmove(&c->line[at], &c->line[at + count], sizeof *c->line * (size_t) (c->n - at - count));
    memmove(&c->len[at], &c->len[at + count], sizeof *c->len * (size_t) (c->n - at - count));
    memmove(&c->cap[at], &c->cap[at + count], sizeof *c->cap * (size_t) (c->n - at - count));
    c->n -= count;
}

/* the two primitives every change is made of; both return where the cursor goes */
static void raw_insert(Code *c, int l, int col, const char *s, int *el, int *ec)
{
    if (c->n_marks) {                   /* the marks after it move on; typed at a mark's edge stays outside */
        size_t pos = off_of(c, l, col), k = strlen(s);
        for (int i = 0; i < c->n_marks; i++) {
            SxCodeMark *m = &c->marks[i];
            if (pos <= m->from)
                m->from += k;
            if (pos < m->to)
                m->to += k;
        }
    }
    /* the line's rest is put after the inserted text */
    int restn = c->len[l] - col;
    char *rest = malloc((size_t) restn + 1);
    memcpy(rest, c->line[l] + col, (size_t) restn);
    c->len[l] = col;
    c->line[l][col] = 0;
    int cur = l;
    const char *p = s;
    for (;;) {
        const char *nl = strchr(p, '\n');
        int k = nl ? (int) (nl - p) : (int) strlen(p);
        line_room(c, cur, c->len[cur] + k);
        memcpy(c->line[cur] + c->len[cur], p, (size_t) k);
        c->len[cur] += k;
        c->line[cur][c->len[cur]] = 0;
        if (!nl)
            break;
        insert_lines(c, cur + 1, 1);
        cur++;
        p = nl + 1;
    }
    *el = cur;
    *ec = c->len[cur];
    line_room(c, cur, c->len[cur] + restn);
    memcpy(c->line[cur] + c->len[cur], rest, (size_t) restn);
    c->len[cur] += restn;
    c->line[cur][c->len[cur]] = 0;
    free(rest);
    if (l < c->state_ok)
        c->state_ok = l;
}

/* the text between two places (l1,c1) before (l2,c2), malloc'd */
static char *range_text(Code *c, int l1, int c1, int l2, int c2)
{
    size_t n = 0;
    for (int l = l1; l <= l2; l++)
        n += (size_t) c->len[l] + 1;
    char *out = malloc(n + 1), *o = out;
    for (int l = l1; l <= l2; l++) {
        int from = l == l1 ? c1 : 0, to = l == l2 ? c2 : c->len[l];
        memcpy(o, c->line[l] + from, (size_t) (to - from));
        o += to - from;
        if (l < l2)
            *o++ = '\n';
    }
    *o = 0;
    return out;
}

static void raw_delete(Code *c, int l1, int c1, int l2, int c2)
{
    if (c->n_marks) {                   /* the marks move back; one inside what goes shrinks */
        size_t a = off_of(c, l1, c1), b = off_of(c, l2, c2), d = b - a;
        for (int i = 0; i < c->n_marks; i++) {
            SxCodeMark *m = &c->marks[i];
            m->from = m->from <= a ? m->from : m->from >= b ? m->from - d : a;
            m->to = m->to <= a ? m->to : m->to >= b ? m->to - d : a;
        }
    }
    int tail = c->len[l2] - c2;
    line_room(c, l1, c1 + tail);
    memmove(c->line[l1] + c1, c->line[l2] + c2, (size_t) tail);
    c->len[l1] = c1 + tail;
    c->line[l1][c->len[l1]] = 0;
    if (l2 > l1)
        remove_lines(c, l1 + 1, l2 - l1);
    if (l1 < c->state_ok)
        c->state_ok = l1;
}

/* ---- undo ---- */
static void push(Op **list, int *n, int *cap, Op op)
{
    if (*n == *cap) {
        *cap = *cap ? *cap * 2 : 64;
        *list = realloc(*list, sizeof **list * (size_t) *cap);
    }
    (*list)[(*n)++] = op;
}

static void clear_redo(Code *c)
{
    if (c->saved_at > c->n_undo)        /* the saved state was in what's thrown away */
        c->saved_at = -1;
    for (int i = 0; i < c->n_redo; i++)
        free(c->redo[i].text);
    c->n_redo = 0;
}

static void changed(Code *c)
{
    c->modified = 1;
    sx_widget_changed(&c->base);
    sx_widget_redraw(&c->base);
}

/* kind: 1 typing, 2 deleting by key, 0 anything else (never joined to the step before) */
static void do_insert(Code *c, int l, int col, const char *s, int kind)
{
    if (!*s)
        return;
    if (!kind || kind != c->last_kind)
        c->group++;
    c->last_kind = kind;
    clear_redo(c);
    push(&c->undo, &c->n_undo, &c->cap_undo, (Op) { 1, l, col, strdup(s), c->group });
    raw_insert(c, l, col, s, &c->cl, &c->cc);
    c->al = c->cl, c->ac = c->cc;
    changed(c);
}

static void do_delete(Code *c, int l1, int c1, int l2, int c2, int kind)
{
    if (l1 == l2 && c1 == c2)
        return;
    if (!kind || kind != c->last_kind)
        c->group++;
    c->last_kind = kind;
    clear_redo(c);
    push(&c->undo, &c->n_undo, &c->cap_undo, (Op) { 0, l1, c1, range_text(c, l1, c1, l2, c2), c->group });
    raw_delete(c, l1, c1, l2, c2);
    c->cl = c->al = l1;
    c->cc = c->ac = c1;
    changed(c);
}

/* where a text inserted at (l, col) ends */
static void end_of(int l, int col, const char *s, int *el, int *ec)
{
    *el = l;
    *ec = col;
    for (const char *p = s; *p; p++)
        if (*p == '\n')
            (*el)++, *ec = 0;
        else
            (*ec)++;
}

static void undo_redo(Code *c, int redo)
{
    Op **from = redo ? &c->redo : &c->undo, **to = redo ? &c->undo : &c->redo;
    int *nf = redo ? &c->n_redo : &c->n_undo, *nt = redo ? &c->n_undo : &c->n_redo,
        *ct = redo ? &c->cap_undo : &c->cap_redo;
    if (!*nf)
        return;
    int g = (*from)[*nf - 1].group;
    while (*nf && (*from)[*nf - 1].group == g) {
        Op op = (*from)[--*nf];
        int insert = redo ? op.insert : !op.insert;
        int el, ec;
        if (insert) {
            raw_insert(c, op.line, op.col, op.text, &el, &ec);
            c->cl = el, c->cc = ec;
        } else {
            end_of(op.line, op.col, op.text, &el, &ec);
            raw_delete(c, op.line, op.col, el, ec);
            c->cl = op.line, c->cc = op.col;
        }
        push(to, nt, ct, op);
    }
    c->al = c->cl, c->ac = c->cc;
    c->last_kind = 0;
    changed(c);
}

/* ---- places ---- */
static int has_sel(Code *c)
{
    return c->al != c->cl || c->ac != c->cc;
}

static void sel_range(Code *c, int *l1, int *c1, int *l2, int *c2)
{
    if (c->al < c->cl || (c->al == c->cl && c->ac < c->cc))
        *l1 = c->al, *c1 = c->ac, *l2 = c->cl, *c2 = c->cc;
    else
        *l1 = c->cl, *c1 = c->cc, *l2 = c->al, *c2 = c->ac;
}

static int column(Code *c, int l, int col)        /* a byte place → its column on the screen */
{
    int x = 0;
    for (int i = 0; i < col && i < c->len[l];) {
        unsigned char ch = (unsigned char) c->line[l][i];
        if (ch == '\t')
            x = (x / c->tab + 1) * c->tab, i++;
        else {
            x++;
            i++;
            while (i < c->len[l] && ((unsigned char) c->line[l][i] & 0xc0) == 0x80)
                i++;
        }
    }
    return x;
}

static int byte_at(Code *c, int l, int want)       /* a column → the byte place nearest to it */
{
    int x = 0, i = 0;
    while (i < c->len[l]) {
        unsigned char ch = (unsigned char) c->line[l][i];
        int nx = ch == '\t' ? (x / c->tab + 1) * c->tab : x + 1;
        if (nx > want)
            return want - x > nx - want ? i + 1 : i;
        x = nx;
        i++;
        while (i < c->len[l] && ((unsigned char) c->line[l][i] & 0xc0) == 0x80)
            i++;
    }
    return i;
}

static int prev_char(Code *c, int l, int i)
{
    if (i <= 0)
        return 0;
    i--;
    while (i > 0 && ((unsigned char) c->line[l][i] & 0xc0) == 0x80)
        i--;
    return i;
}

static int next_char(Code *c, int l, int i)
{
    if (i >= c->len[l])
        return c->len[l];
    i++;
    while (i < c->len[l] && ((unsigned char) c->line[l][i] & 0xc0) == 0x80)
        i++;
    return i;
}

static int word_ch(unsigned char ch)
{
    return isalnum(ch) || ch == '_' || ch >= 0x80;
}

static int rows(Code *c)
{
    return c->lh ? c->base.h / c->lh : 1;
}

static int gutter(Code *c)
{
    int digits = 1;
    for (int n = c->n; n >= 10; n /= 10)
        digits++;
    if (digits < 3)
        digits = 3;
    return (digits + 2) * c->cw;
}

/* wrapping: how many columns a row has, how many rows a line takes */
static int sb_width(SxWidget *w);
static int wrap_cols(Code *c)
{
    int k = (c->base.w - gutter(c) - sb_width(&c->base) - c->cw) / (c->cw ? c->cw : 1);
    return k < 10 ? 10 : k;
}

/* where each row of a wrapped line starts (screen columns): after the last space that still fits,
 * else (one long word) where the row is full; how many rows */
#define MAX_ROWS 512
static int row_starts(Code *c, int l, int *st)
{
    int wc = wrap_cols(c), n = 1, col = 0, last_space = -1;
    st[0] = 0;
    for (int b = 0; b < c->len[l] && n < MAX_ROWS;) {
        unsigned char ch = (unsigned char) c->line[l][b];
        int w = ch == '\t' ? (col / c->tab + 1) * c->tab - col : 1;
        if (col + w - st[n - 1] > wc) { /* doesn't fit: the row ends at the last space, or here */
            st[n] = last_space > st[n - 1] ? last_space : col;
            n++;
            last_space = -1;
            continue;                   /* this character again, in the new row */
        }
        col += w;
        if (ch == ' ' || ch == '\t')
            last_space = col;           /* a row may start after it */
        b++;
        while (b < c->len[l] && ((unsigned char) c->line[l][b] & 0xc0) == 0x80)
            b++;
    }
    return n;
}

static int line_rows(Code *c, int l)
{
    if (!c->wrap)
        return 1;
    int st[MAX_ROWS];
    return row_starts(c, l, st);
}

/* wrapping counts rows, not lines: all of them, how far down the view starts, the view from there */
static int all_rows(Code *c)
{
    if (!c->wrap)
        return c->n;
    int s = 0;
    for (int l = 0; l < c->n; l++)
        s += line_rows(c, l);
    return s;
}

static int view_row(Code *c)
{
    if (!c->wrap)
        return c->top;
    int s = c->top_row;
    for (int l = 0; l < c->top && l < c->n; l++)
        s += line_rows(c, l);
    return s;
}

static void row_line(Code *c, int row, int *l, int *r)     /* which line's which row */
{
    int ln = 0;
    if (row < 0)
        row = 0;
    while (ln < c->n - 1 && row >= line_rows(c, ln))
        row -= line_rows(c, ln++);
    int lr = line_rows(c, ln);
    *l = ln;
    *r = row < lr ? row : lr - 1;
}

static void view_to(Code *c, int row)
{
    if (!c->wrap) {
        c->top = row;
        c->top_row = 0;
        return;
    }
    row_line(c, row, &c->top, &c->top_row);
}

/* a screen column of line l: its row and its column in that row (st, n: row_starts) */
static void col_row(const int *st, int n, int col, int *row, int *x)
{
    int r = 0;
    while (r + 1 < n && col >= st[r + 1])
        r++;
    *row = r;
    *x = col - st[r];
}

static void follow(Code *c)                         /* the cursor in view */
{
    if (c->wrap) {                      /* rows, not lines: the cursor's row in view */
        int r = rows(c), st[MAX_ROWS], nst = row_starts(c, c->cl, st), crow, cx;
        col_row(st, nst, column(c, c->cl, c->cc), &crow, &cx);
        if (c->cl < c->top || (c->cl == c->top && crow < c->top_row)) {
            c->top = c->cl;
            c->top_row = crow;
        }
        int used = crow + 1 - c->top_row;   /* rows from the view's top down to the cursor's */
        for (int l = c->top; l < c->cl; l++)
            used += line_rows(c, l);
        if (used > r)
            view_to(c, view_row(c) + used - r);
        c->left = 0;
        return;
    }
    int r = rows(c);
    if (c->cl < c->top)
        c->top = c->cl;
    if (c->cl >= c->top + r)
        c->top = c->cl - r + 1;
    if (c->top < 0)
        c->top = 0;
    int x = column(c, c->cl, c->cc) * c->cw, room = c->base.w - gutter(c) - c->cw;
    if (x < c->left)
        c->left = x - 4 * c->cw < 0 ? 0 : x - 4 * c->cw;
    if (x > c->left + room)
        c->left = x - room + 4 * c->cw;
}

/* ---- the languages ---- */
typedef struct {
    const char *line_comment, *block_open, *block_close;
    const char *keywords, *types;       /* space-separated */
    int preproc_hash;                   /* # at a line's start: the preprocessor (C) */
    int triple;                         /* """ and ''' strings (Python) */
    int tags;                           /* <tags> (HTML) */
} Lang;

static const Lang LANGS[] = {
    [L_NONE] = { 0 },
    [L_C] = { "//", "/*", "*/",
              "if else for while do switch case default break continue return goto sizeof typedef struct union enum "
              "static extern const volatile inline register restrict NULL true false",
              "void char short int long float double signed unsigned bool size_t ssize_t uint8_t uint16_t uint32_t "
              "uint64_t int8_t int16_t int32_t int64_t FILE pid_t off_t time_t", 1, 0, 0 },
    [L_SHELL] = { "#", NULL, NULL,
                  "if then else elif fi for while until do done case esac in function return local export readonly "
                  "set unset shift exit break continue source eval exec echo print read test true false",
                  NULL, 0, 0, 0 },
    [L_PYTHON] = { "#", NULL, NULL,
                   "if elif else for while break continue return def class lambda import from as with try except "
                   "finally raise pass yield global nonlocal assert del in is not and or async await True False None",
                   "int str float bool list dict set tuple bytes object self", 0, 1, 0 },
    [L_PHP] = { "//", "/*", "*/",
                "if else elseif for foreach while do switch case default break continue return function class new "
                "public private protected static const echo print require require_once include include_once use "
                "namespace try catch finally throw as array isset empty unset null true false fn match",
                "int string float bool array object mixed void self", 0, 0, 1 },
    [L_JS] = { "//", "/*", "*/",
               "if else for while do switch case default break continue return function class new const let var "
               "this typeof instanceof in of try catch finally throw async await import export from null undefined "
               "true false",
               NULL, 0, 0, 0 },
    [L_CSS] = { NULL, "/*", "*/", "important media import font-face keyframes root", NULL, 0, 0, 0 },
    [L_HTML] = { NULL, "<!--", "-->", NULL, NULL, 0, 0, 1 },
    [L_LUA] = { "--", "--[[", "]]",
                "if then else elseif end for while repeat until do return function local break in and or not nil "
                "true false goto",
                NULL, 0, 0, 0 },
    [L_MARKDOWN] = { NULL, NULL, NULL, NULL, NULL, 0, 0, 0 },
    [L_JSON] = { NULL, NULL, NULL, "true false null", NULL, 0, 0, 0 },
    [L_CONF] = { "#", NULL, NULL, "yes no true false on off", NULL, 0, 0, 0 },
    [L_DIFF] = { 0 },
    [L_PERL] = { "#", NULL, NULL,
                 "if elsif else unless for foreach while until do last next redo return sub my our local use require "
                 "package print printf say die warn eq ne lt gt le ge and or not undef",
                 NULL, 0, 0, 0 },
    [L_YAML] = { "#", NULL, NULL, "true false yes no on off null", NULL, 0, 0, 0 },
    [L_SQL] = { "--", "/*", "*/",
                "select from where and or not insert into values update set delete create table drop alter index "
                "primary key foreign references join left right inner outer on group by order having limit offset "
                "distinct as is null like in between union all exists case when then else end begin commit rollback "
                "SELECT FROM WHERE AND OR NOT INSERT INTO VALUES UPDATE SET DELETE CREATE TABLE DROP ALTER INDEX PRIMARY "
                "KEY FOREIGN REFERENCES JOIN LEFT RIGHT INNER OUTER ON GROUP BY ORDER HAVING LIMIT OFFSET DISTINCT AS IS "
                "NULL LIKE IN BETWEEN UNION ALL EXISTS CASE WHEN THEN ELSE END BEGIN COMMIT ROLLBACK",
                "int integer text varchar char real float double boolean date timestamp blob INT INTEGER TEXT VARCHAR "
                "CHAR REAL FLOAT DOUBLE BOOLEAN DATE TIMESTAMP BLOB", 0, 0, 0 },
    [L_RUST] = { "//", "/*", "*/",
                 "fn let mut if else match for while loop break continue return struct enum impl trait pub use mod "
                 "crate self super where as in ref move unsafe async await const static dyn true false Some None Ok Err",
                 "i8 i16 i32 i64 i128 isize u8 u16 u32 u64 u128 usize f32 f64 bool char str String Vec Option Result Box "
                 "Self", 0, 0, 0 },
    [L_GO] = { "//", "/*", "*/",
               "package import func var const type struct interface map chan if else for range switch case default "
               "break continue return go defer select fallthrough goto nil true false",
               "int int8 int16 int32 int64 uint uint8 uint16 uint32 uint64 float32 float64 string bool byte rune error "
               "any", 0, 0, 0 },
};

static int has_word(const char *list, const char *w, int n)
{
    if (!list)
        return 0;
    for (const char *p = list; *p;) {
        const char *e = strchr(p, ' ');
        int k = e ? (int) (e - p) : (int) strlen(p);
        if (k == n && !strncmp(p, w, (size_t) n))
            return 1;
        if (!e)
            break;
        p = e + 1;
    }
    return 0;
}

/* tokenizes line l from state st into kinds[] (one per byte); returns the state at its end:
 * 0 nothing open, 1 in a block comment, 2 in a """ string, 3 in a ''' string */
static int tokenize(Code *c, int l, int st, unsigned char *kinds)
{
    const Lang *g = &LANGS[c->lang];
    const char *s = c->line[l];
    int n = c->len[l], i = 0;
    memset(kinds, T_TEXT, (size_t) n);
    if (c->lang == L_NONE)              /* plain text: no colours (an apostrophe in "that's" isn't a string) */
        return 0;
    if (c->lang == L_DIFF) {            /* a whole line by its first character: + new, - gone, @@ where */
        int k = !n ? T_TEXT : !strncmp(s, "@@", 2) ? T_KEYWORD : !strncmp(s, "+++", 3) || !strncmp(s, "---", 3) ||
                                                                  !strncmp(s, "diff ", 5) ? T_PREPROC
              : s[0] == '+' ? T_STRING : s[0] == '-' ? T_NUMBER : T_TEXT;
        memset(kinds, k, (size_t) n);
        return 0;
    }
    if (c->lang == L_MARKDOWN) {
        if (n && s[0] == '#')
            memset(kinds, T_KEYWORD, (size_t) n);
        else if (n >= 3 && !strncmp(s, "```", 3))
            memset(kinds, T_COMMENT, (size_t) n);
        return 0;
    }
    if (g->preproc_hash) {
        int k = 0;
        while (k < n && (s[k] == ' ' || s[k] == '\t'))
            k++;
        if (k < n && s[k] == '#') {
            memset(kinds, T_PREPROC, (size_t) n);
            return 0;
        }
    }
    while (i < n) {
        if (st == 1) {                              /* inside a block comment */
            const char *e = g->block_close ? strstr(s + i, g->block_close) : NULL;
            int end = e ? (int) (e - s) + (int) strlen(g->block_close) : n;
            memset(kinds + i, T_COMMENT, (size_t) (end - i));
            i = end;
            if (e)
                st = 0;
            continue;
        }
        if (st == 2 || st == 3) {                   /* inside a triple-quoted string */
            const char *q = st == 2 ? "\"\"\"" : "'''", *e = strstr(s + i, q);
            int end = e ? (int) (e - s) + 3 : n;
            memset(kinds + i, T_STRING, (size_t) (end - i));
            i = end;
            if (e)
                st = 0;
            continue;
        }
        if (g->block_open && !strncmp(s + i, g->block_open, strlen(g->block_open))) {
            st = 1;
            int k = (int) strlen(g->block_open);
            memset(kinds + i, T_COMMENT, (size_t) k);
            i += k;
            continue;
        }
        if (g->line_comment && !strncmp(s + i, g->line_comment, strlen(g->line_comment)) &&
            (c->lang != L_SHELL || i == 0 || isspace((unsigned char) s[i - 1]))) {
            memset(kinds + i, T_COMMENT, (size_t) (n - i));
            break;
        }
        if (g->triple && (!strncmp(s + i, "\"\"\"", 3) || !strncmp(s + i, "'''", 3))) {
            st = s[i] == '"' ? 2 : 3;
            memset(kinds + i, T_STRING, 3);
            i += 3;
            continue;
        }
        char ch = s[i];
        if (ch == '"' || ch == '\'' || (ch == '`' && c->lang == L_JS)) {
            int k = i + 1;
            while (k < n && s[k] != ch) {
                if (s[k] == '\\' && k + 1 < n)
                    k++;
                k++;
            }
            if (k < n)
                k++;
            memset(kinds + i, T_STRING, (size_t) (k - i));
            i = k;
            continue;
        }
        if (g->tags && ch == '<' && i + 1 < n && (isalpha((unsigned char) s[i + 1]) || s[i + 1] == '/')) {
            int k = i + 1;
            while (k < n && s[k] != ' ' && s[k] != '>')
                k++;
            memset(kinds + i, T_TAG, (size_t) (k - i));
            i = k;
            continue;
        }
        if (isdigit((unsigned char) ch) && (i == 0 || !word_ch((unsigned char) s[i - 1]))) {
            int k = i;
            while (k < n && (isalnum((unsigned char) s[k]) || s[k] == '.' || s[k] == '_'))
                k++;
            memset(kinds + i, T_NUMBER, (size_t) (k - i));
            i = k;
            continue;
        }
        if (word_ch((unsigned char) ch) || (c->lang == L_PHP && ch == '$')) {
            int k = i + 1;
            while (k < n && word_ch((unsigned char) s[k]))
                k++;
            int kind = has_word(g->keywords, s + i, k - i) ? T_KEYWORD : has_word(g->types, s + i, k - i) ? T_TYPE
                                                                                                           : T_TEXT;
            if (c->lang == L_CSS && kind == T_TEXT && k < n && s[k] == ':')
                kind = T_TYPE;              /* a property */
            if (c->lang == L_CONF && kind == T_TEXT && i == 0)
                kind = T_TYPE;              /* a key at a line's start */
            memset(kinds + i, (unsigned char) kind, (size_t) (k - i));
            i = k;
            continue;
        }
        i++;
    }
    return st;
}

/* the state at line l's start, worked out from the last line known */
static int state_at(Code *c, int l)
{
    static unsigned char *tmp;
    static int tmp_n;
    if (c->state_ok == 0) {
        c->state[0] = 0;
        c->state_ok = 1;
    }
    while (c->state_ok <= l && c->state_ok < c->n) {
        int k = c->state_ok - 1;
        if (c->len[k] + 1 > tmp_n) {
            tmp_n = c->len[k] + 64;
            tmp = realloc(tmp, (size_t) tmp_n);
        }
        c->state[c->state_ok] = (unsigned char) tokenize(c, k, c->state[k], tmp);
        c->state_ok++;
    }
    return c->state[l < c->n ? l : c->n - 1];
}

/* ---- painting ---- */
static void colour_of(SxApp *a, int kind, XftColor *out)
{
    SxTheme *t = &a->theme;
    switch (kind) {
    case T_KEYWORD:
        *out = t->accent;
        break;
    case T_TYPE:
        *out = t->focus;
        break;
    case T_STRING:
        *out = t->ok;
        break;
    case T_COMMENT:
        *out = t->dim;
        break;
    case T_NUMBER:
        *out = t->danger;
        break;
    case T_PREPROC:
    case T_TAG:
        sx_color_mix(a, &t->accent, &t->focus, 50, out);
        break;
    default:
        *out = t->fg;
    }
}

/* ---- the scroll bar: only when there's more than fits ---- */
static int sb_width(SxWidget *w)
{
    return sx_px(w->win->app, 10);
}

static int sb_shown(Code *c)
{
    return all_rows(c) > rows(c);
}

/* its thumb: where (y, from the widget's top) and how tall */
static void sb_thumb(Code *c, int *ty, int *th)
{
    SxWidget *w = &c->base;
    int h = w->h, r = rows(c), least = sx_px(w->win->app, 28), n = all_rows(c);
    *th = n > 0 ? (int) ((long) h * r / n) : h;
    if (*th < least)
        *th = least;
    if (*th > h)
        *th = h;
    int span = n - r / 2 > 0 ? n - r / 2 : 1;   /* as far as the wheel goes */
    *ty = (int) ((long) (h - *th) * view_row(c) / span);
    if (*ty > h - *th)
        *ty = h - *th;
}

static void sb_to(Code *c, int y)       /* the thumb's top at y: the lines follow */
{
    SxWidget *w = &c->base;
    int ty, th;
    sb_thumb(c, &ty, &th);
    int n = all_rows(c), span = n - rows(c) / 2 > 0 ? n - rows(c) / 2 : 1;
    int top = w->h - th > 0 ? (int) ((long) y * span / (w->h - th)) : 0;
    if (top > span)
        top = span;
    if (top < 0)
        top = 0;
    if (top != view_row(c)) {
        view_to(c, top);
        sx_widget_redraw(w);
    }
}

static int bracket_pair(Code *c, int *l1, int *c1, int *l2, int *c2);

/* a column's row (y) or its column in that row (x) */
static int rcol(const int *st, int n, int col, int want_row)
{
    int row, x;
    col_row(st, n, col, &row, &x);
    return want_row ? row : x;
}

static void paint(SxWidget *w, SxCanvas *cv)
{
    Code *c = (Code *) w;
    SxApp *a = w->win->app;
    SxTheme *t = &a->theme;
    /* the darker colour of the sidebars: easier on the eyes for long reading */
    sx_fill(cv, &t->sidebar, w->x, w->y, w->w, w->h);
    int g = gutter(c), r = rows(c) + 1;
    XftColor gbg, lineh, sel, black = t->sidebar;
    black.color.red = black.color.green = black.color.blue = 0;
    sx_color_mix(a, &t->sidebar, &black, 25, &gbg);
    sx_color_mix(a, &t->sidebar, &t->fg, 4, &lineh);
    sx_color_mix(a, &t->sidebar, &t->accent, 30, &sel);
    sx_fill(cv, &gbg, w->x, w->y, g - c->cw / 2, w->h);
    int l1, c1, l2, c2;
    sel_range(c, &l1, &c1, &l2, &c2);
    int sel_on = has_sel(c);
    int bl1 = -1, bc1 = 0, bl2 = -1, bc2 = 0;      /* the bracket at the cursor and its partner */
    if (w->focus && !sel_on)
        bracket_pair(c, &bl1, &bc1, &bl2, &bc2);
    XftColor quietws;                   /* spaces and tabs shown: barely there */
    sx_color_mix(a, &t->sidebar, &t->dim, 45, &quietws);
    static unsigned char *kinds;
    static int kinds_n;
    int st = c->top < c->n ? state_at(c, c->top) : 0;
    static int rst[MAX_ROWS];           /* the line's rows: where each starts (wrapping) */
    int nrst = 1;
#define RX(col) (x0 + rcol(rst, nrst, col, 0) * c->cw)
#define RY(col) (y + rcol(rst, nrst, col, 1) * c->lh)
    if (!c->wrap)
        c->top_row = 0;
    else if (c->top < c->n && c->top_row >= line_rows(c, c->top))   /* narrower now: fewer rows */
        c->top_row = line_rows(c, c->top) - 1;
    int yrow = -c->top_row;             /* wrapping: the top line's first rows above the view */
    size_t line_off = off_of(c, c->top, 0);     /* where each line begins in the whole text */
    for (int l = c->top; l < c->n && yrow < r; line_off += (size_t) c->len[l] + 1, l++) {
        nrst = c->wrap ? row_starts(c, l, rst) : (rst[0] = 0, 1);
        int nr = nrst, y = w->y + yrow * c->lh;
        yrow += nr;
        int base0 = (c->lh - c->font->height) / 2;     /* the text's top inside a row */
        /* the cursor's line, quietly */
        if (l == c->cl && !sel_on) {
            int fy = y < w->y ? w->y : y;
            sx_fill(cv, &lineh, w->x + g - c->cw / 2, fy, w->w - g + c->cw / 2, y + c->lh * nr - fy);
        }
        /* its number (on its first row) */
        char num[16];
        snprintf(num, sizeof num, "%d", l + 1);
        int nw = (int) strlen(num) * c->cw;
        if (y >= w->y) {                /* its first row in view */
            sx_canvas_clip(cv, w->x, y, g, c->lh);
            sx_text_draw(cv, c->font, l == c->cl ? &t->fg : &t->dim, w->x + g - c->cw - nw, y + base0, num, (int) strlen(num));
            sx_canvas_unclip(cv);
        }
        sx_canvas_clip(cv, w->x + g, w->y, w->w - g, w->h);
        int x0 = w->x + g - c->left;
        /* the selection on this line (row by row when it wraps) */
        if (sel_on && l >= l1 && l <= l2) {
            int from = l == l1 ? column(c, l, c1) : 0, to = l == l2 ? column(c, l, c2) : column(c, l, c->len[l]) + 1;
            while (from < to) {
                int fr, fx;
                col_row(rst, nrst, from, &fr, &fx);
                int row_end = fr + 1 < nrst ? rst[fr + 1] : 1 << 30, until = to < row_end ? to : row_end;
                sx_fill(cv, &sel, RX(from), RY(from), (until - from) * c->cw, c->lh);
                from = until;
            }
        }
        /* the text, in runs of the same colour (a run ends at a tab and where a row ends) */
        if (c->len[l] + 1 > kinds_n) {
            kinds_n = c->len[l] + 64;
            kinds = realloc(kinds, (size_t) kinds_n);
        }
        int next = tokenize(c, l, st, kinds);
        if (l + 1 < c->n && c->state_ok > l + 1 && c->state[l + 1] != next)
            c->state_ok = l + 1;            /* what follows changed: worked out again */
        st = next;
        /* marks over it (sx_code_marks): their kinds over the colours; an accent bar in the margin */
        int marked = 0;
        for (int i = 0; i < c->n_marks; i++) {
            SxCodeMark *m = &c->marks[i];
            size_t ls = line_off, le = line_off + (size_t) c->len[l];
            if (m->to <= m->from || m->from > le || m->to <= ls)
                continue;
            if (m->from == le && m->to > le)    /* starts at the line's end: the next line's */
                continue;
            marked = 1;
            size_t ma = m->from > ls ? m->from - ls : 0, mz = m->to - ls < (size_t) c->len[l] ? m->to - ls : (size_t) c->len[l];
            for (size_t k = ma; k < mz; k++)
                kinds[k] = (unsigned char) (MK_BASE + m->kind + (i == c->cur_mark ? 8 : 0));
        }
        if (marked) {
            int bw2 = sx_px(a, 3) > 2 ? sx_px(a, 3) : 2, fy = y < w->y ? w->y : y;
            sx_canvas_unclip(cv);
            sx_fill(cv, &t->accent, w->x + g - c->cw / 2 - bw2, fy, bw2, y + c->lh * nr - fy);
            sx_canvas_clip(cv, w->x + g, w->y, w->w - g, w->h);
        }
        int col = 0;
        for (int b = 0; b < c->len[l];) {
            int e = b, kind = kinds[b];
            if (c->line[l][b] == '\t') {
                col = (col / c->tab + 1) * c->tab;
                b++;
                continue;
            }
            int rr, rx;
            col_row(rst, nrst, col, &rr, &rx);
            int cols = 0, row_left = rr + 1 < nrst ? rst[rr + 1] - col : 1 << 30;
            while (e < c->len[l] && kinds[e] == kind && c->line[l][e] != '\t' && cols < row_left) {
                e++;
                while (e < c->len[l] && ((unsigned char) c->line[l][e] & 0xc0) == 0x80)
                    e++;
                cols++;
            }
            int px = RX(col);
            if (px + cols * c->cw >= w->x + g && px < w->x + w->w) {
                XftColor col_k;
                int mk = kind >= MK_BASE ? (kind - MK_BASE) & 7 : 0, now = kind >= MK_BASE && (kind - MK_BASE) & 8;
                if (mk == SX_MARK_NEW) {        /* new: on a faint accent ground (stronger: the one you're on) */
                    XftColor ground;
                    sx_color_mix(a, &t->sidebar, &t->accent, now ? 34 : 16, &ground);
                    sx_fill(cv, &ground, px, RY(col), cols * c->cw, c->lh);
                }
                if (mk == SX_MARK_OLD)
                    col_k = t->dim;
                else if (mk)
                    col_k = t->fg;
                else
                    colour_of(a, kind, &col_k);
                sx_text_draw(cv, c->font, &col_k, px, RY(col) + base0, c->line[l] + b, e - b);
                if (mk == SX_MARK_OLD) {        /* old: a thin line through it */
                    int sw = sx_px(a, 1) > 0 ? sx_px(a, 1) : 1;
                    sx_fill(cv, now ? &t->accent : &t->dim, px, RY(col) + c->lh / 2, cols * c->cw, sw);
                }
                if (mk == SX_MARK_NOTE) {       /* a note: a dotted line under it */
                    int sw = sx_px(a, 2) > 0 ? sx_px(a, 2) : 1;
                    for (int dx = 0; dx < cols * c->cw; dx += 3 * sw)
                        sx_fill(cv, now ? &t->accent : &t->focus, px + dx, RY(col) + c->lh - sw - 1, sw * 2, sw);
                }
            }
            col += cols;
            b = e;
        }
        /* spaces as ·, tabs as →, quietly */
        if (c->show_ws) {
            int cc2 = 0;
            for (int b = 0; b < c->len[l]; b++) {
                unsigned char ch = (unsigned char) c->line[l][b];
                if (ch == ' ') {
                    sx_text_draw(cv, c->font, &quietws, RX(cc2), RY(cc2) + base0, "·", (int) strlen("·"));
                    cc2++;
                } else if (ch == '\t') {
                    sx_text_draw(cv, c->font, &quietws, RX(cc2), RY(cc2) + base0, "→", (int) strlen("→"));
                    cc2 = (cc2 / c->tab + 1) * c->tab;
                } else if ((ch & 0xc0) != 0x80) {
                    cc2++;
                }
            }
        }
        /* the bracket and its partner: underlined in the accent */
        if (l == bl1 || l == bl2) {
            int bw2 = sx_px(a, 2) > 0 ? sx_px(a, 2) : 1;
            if (l == bl1) {
                int k = column(c, l, bc1);
                sx_fill(cv, &t->accent, RX(k), RY(k) + c->lh - bw2, c->cw, bw2);
            }
            if (l == bl2) {
                int k = column(c, l, bc2);
                sx_fill(cv, &t->accent, RX(k), RY(k) + c->lh - bw2, c->cw, bw2);
            }
        }
        /* the cursor */
        if (l == c->cl && w->focus) {
            int k = column(c, l, c->cc);
            sx_fill(cv, &t->accent, RX(k), RY(k) + 1, sx_px(a, 2), c->lh - 2);
        }
        sx_canvas_unclip(cv);
    }
#undef RX
#undef RY
    if (sb_shown(c)) {                  /* the scroll bar, over the text's right edge */
        int bw = sb_width(w), ty, th;
        sb_thumb(c, &ty, &th);
        XftColor track, thumb;
        sx_color_mix(a, &t->sidebar, &t->fg, 4, &track);
        sx_color_mix(a, &t->sidebar, &t->fg, c->sb_drag ? 45 : 25, &thumb);
        sx_fill(cv, &track, w->x + w->w - bw, w->y, bw, w->h);
        sx_rrect(cv, &thumb, w->x + w->w - bw + sx_px(a, 2), w->y + ty, bw - sx_px(a, 4), th, sx_px(a, 3));
    }
}

/* ---- changes of several pieces, undone as one ---- */
static void grp_begin(Code *c)
{
    c->group++;
    c->last_kind = -1;
    clear_redo(c);
}

static void grp_ins(Code *c, int l, int col, const char *s)
{
    int el, ec;
    push(&c->undo, &c->n_undo, &c->cap_undo, (Op) { 1, l, col, strdup(s), c->group });
    raw_insert(c, l, col, s, &el, &ec);
}

static void grp_del(Code *c, int l1, int c1, int l2, int c2)
{
    if (l1 == l2 && c1 == c2)
        return;
    push(&c->undo, &c->n_undo, &c->cap_undo, (Op) { 0, l1, c1, range_text(c, l1, c1, l2, c2), c->group });
    raw_delete(c, l1, c1, l2, c2);
}

/* the lines the selection touches (one ending at a line's start leaves that line out) */
static void sel_lines(Code *c, int *a, int *b)
{
    int l1, c1, l2, c2;
    sel_range(c, &l1, &c1, &l2, &c2);
    if (l2 > l1 && c2 == 0)
        l2--;
    *a = l1, *b = l2;
}

static int indent_of(Code *c, int l)
{
    int k = 0;
    while (k < c->len[l] && (c->line[l][k] == ' ' || c->line[l][k] == '\t'))
        k++;
    return k;
}

/* Ctrl+/: commented out, or in again when they all are (the language's line comment, else its
 * block marks around each line) */
static void toggle_comment(Code *c)
{
    const Lang *L = &LANGS[c->lang];
    const char *open = L->line_comment ? L->line_comment : L->block_open;
    const char *close = L->line_comment ? NULL : L->block_close;
    if (!open)
        return;
    int a, b, all = 1, any = 0, minind = 1 << 30;
    sel_lines(c, &a, &b);
    size_t ol = strlen(open), cl = close ? strlen(close) : 0;
    for (int l = a; l <= b; l++) {
        int k = indent_of(c, l);
        if (k == c->len[l])
            continue;                   /* empty: left as it is */
        any = 1;
        if (k < minind)
            minind = k;
        if (strncmp(c->line[l] + k, open, ol))
            all = 0;
    }
    if (!any)
        return;
    grp_begin(c);
    for (int l = a; l <= b; l++) {
        int k = indent_of(c, l);
        if (k == c->len[l])
            continue;
        if (all) {                      /* out: the mark, the space after it, the closing one */
            if (close) {
                int e = c->len[l];
                while (e > 0 && (c->line[l][e - 1] == ' ' || c->line[l][e - 1] == '\t'))
                    e--;
                if (e >= (int) cl && !strncmp(c->line[l] + e - cl, close, cl)) {
                    int from = e - (int) cl;
                    if (from > 0 && c->line[l][from - 1] == ' ')
                        from--;
                    grp_del(c, l, from, l, e);
                }
            }
            int n = (int) ol + (c->line[l][k + ol] == ' ');
            grp_del(c, l, k, l, k + n);
        } else {                        /* in: at the shallowest indentation, so they line up */
            char m[16];
            snprintf(m, sizeof m, "%s ", open);
            grp_ins(c, l, minind, m);
            if (close) {
                char e[16];
                snprintf(e, sizeof e, " %s", close);
                grp_ins(c, l, c->len[l], e);
            }
        }
    }
    c->al = a, c->ac = 0;
    c->cl = b, c->cc = c->len[b];
    changed(c);
}

/* Ctrl+D: the lines once more, under them; the copy is selected */
static void duplicate_lines(Code *c)
{
    int a, b;
    sel_lines(c, &a, &b);
    char *t = range_text(c, a, 0, b, c->len[b]);
    size_t n = strlen(t);
    char *ins = malloc(n + 2);
    ins[0] = '\n';
    memcpy(ins + 1, t, n + 1);
    grp_begin(c);
    grp_ins(c, b, c->len[b], ins);
    free(ins);
    free(t);
    int k = b - a + 1;
    c->al = a + k, c->ac = 0;
    c->cl = b + k, c->cc = c->len[b + k];
    changed(c);
    follow(c);
}

/* Alt+↑ / Alt+↓: the lines change places with the one above / below */
static void move_lines(Code *c, int down)
{
    int a, b;
    sel_lines(c, &a, &b);
    if ((!down && a == 0) || (down && b + 1 >= c->n))
        return;
    int ka = c->al, kac = c->ac, kc = c->cl, kcc = c->cc;
    grp_begin(c);
    if (!down) {                        /* the line above goes below them */
        char *above = range_text(c, a - 1, 0, a - 1, c->len[a - 1]);
        grp_del(c, a - 1, 0, a, 0);
        size_t n = strlen(above);
        char *ins = malloc(n + 2);
        ins[0] = '\n';
        memcpy(ins + 1, above, n + 1);
        grp_ins(c, b - 1, c->len[b - 1], ins);
        free(ins);
        free(above);
        ka--, kc--;
    } else {                            /* the line below goes above them */
        char *below = range_text(c, b + 1, 0, b + 1, c->len[b + 1]);
        grp_del(c, b, c->len[b], b + 1, c->len[b + 1]);
        size_t n = strlen(below);
        char *ins = malloc(n + 2);
        memcpy(ins, below, n);
        ins[n] = '\n';
        ins[n + 1] = 0;
        grp_ins(c, a, 0, ins);
        free(ins);
        free(below);
        ka++, kc++;
    }
    c->al = ka, c->ac = kac < c->len[ka] ? kac : c->len[ka];
    c->cl = kc, c->cc = kcc < c->len[kc] ? kcc : c->len[kc];
    changed(c);
    follow(c);
}

/* one step of indentation, as Tab types it */
static void indent_unit(Code *c, char *out, size_t n)
{
    int k = c->spaces ? c->tab : 1;
    if ((size_t) k >= n)
        k = (int) n - 1;
    memset(out, c->spaces ? ' ' : '\t', (size_t) k);
    out[k] = 0;
}

/* the bracket at (or just before) the cursor and its partner; 0 when there's none */
static int bracket_pair(Code *c, int *l1, int *c1, int *l2, int *c2)
{
    static const char OPEN[] = "([{", CLOSE[] = ")]}";
    int l = c->cl, col = -1;
    if (c->cc < c->len[l] && strchr("()[]{}", c->line[l][c->cc]) && c->line[l][c->cc])
        col = c->cc;
    else if (c->cc > 0 && strchr("()[]{}", c->line[l][c->cc - 1]) && c->line[l][c->cc - 1])
        col = c->cc - 1;
    if (col < 0)
        return 0;
    char ch = c->line[l][col];
    const char *o = strchr(OPEN, ch);
    char want = o ? CLOSE[o - OPEN] : OPEN[strchr(CLOSE, ch) - CLOSE];
    int dir = o ? 1 : -1, depth = 0, steps = 0;
    int pl = l, pc = col;
    while (steps++ < 200000) {
        pc += dir;
        while (pc < 0 || pc >= c->len[pl]) {    /* on to the next / previous line */
            pl += dir;
            if (pl < 0 || pl >= c->n || (pl - l) * dir > 3000)
                return 0;
            pc = dir > 0 ? 0 : c->len[pl] - 1;
            if (c->len[pl] == 0)
                continue;
            break;
        }
        if (pc < 0 || pc >= c->len[pl])
            continue;
        char x = c->line[pl][pc];
        if (x == ch)
            depth++;
        else if (x == want) {
            if (!depth) {
                *l1 = l, *c1 = col, *l2 = pl, *c2 = pc;
                return 1;
            }
            depth--;
        }
    }
    return 0;
}

/* ---- the keys ---- */
static char *selected_text(SxWidget *w);

static void move_to(Code *c, int l, int col, int select)
{
    c->cl = l;
    c->cc = col;
    if (!select)
        c->al = l, c->ac = col;
    else if (has_sel(c))                    /* mouse, Shift+keys, Ctrl+A: offered as the selection */
        sx_primary_claim(&c->base, selected_text);
    c->last_kind = 0;
    follow(c);
    sx_widget_redraw(&c->base);
}

static void delete_sel(Code *c)
{
    int l1, c1, l2, c2;
    sel_range(c, &l1, &c1, &l2, &c2);
    do_delete(c, l1, c1, l2, c2, 0);
}

static void insert_here(Code *c, const char *s, int kind)
{
    if (has_sel(c))
        delete_sel(c);
    do_insert(c, c->cl, c->cc, s, kind);
    follow(c);
}

static void indent_lines(Code *c, int out)
{
    int l1, c1, l2, c2;
    sel_range(c, &l1, &c1, &l2, &c2);
    if (l2 > l1 && c2 == 0)
        l2--;                               /* a selection ending at a line's start leaves that line */
    c->group++;
    c->last_kind = -1;
    for (int l = l1; l <= l2; l++) {
        if (out) {
            int k = 0;
            if (c->line[l][0] == '\t')
                k = 1;
            else
                while (k < c->tab && k < c->len[l] && c->line[l][k] == ' ')
                    k++;
            if (k) {
                clear_redo(c);
                push(&c->undo, &c->n_undo, &c->cap_undo, (Op) { 0, l, 0, range_text(c, l, 0, l, k), c->group });
                raw_delete(c, l, 0, l, k);
            }
        } else if (c->len[l]) {
            char ind[64];
            int k = c->spaces ? c->tab : 1;
            memset(ind, c->spaces ? ' ' : '\t', (size_t) k);
            ind[k] = 0;
            int el, ec;
            clear_redo(c);
            push(&c->undo, &c->n_undo, &c->cap_undo, (Op) { 1, l, 0, strdup(ind), c->group });
            raw_insert(c, l, 0, ind, &el, &ec);
        }
    }
    c->al = l1, c->ac = 0;
    c->cl = l2, c->cc = c->len[l2];
    changed(c);
}

static void copy_sel(Code *c)
{
    if (!has_sel(c))
        return;
    int l1, c1, l2, c2;
    sel_range(c, &l1, &c1, &l2, &c2);
    char *s = range_text(c, l1, c1, l2, c2);
    sx_clip_set(c->base.win->app, s, 0);
    free(s);
}

/* the selection, for a middle click elsewhere (PRIMARY) */
static char *selected_text(SxWidget *w)
{
    Code *c = (Code *) w;
    if (!has_sel(c))
        return NULL;
    int l1, c1, l2, c2;
    sel_range(c, &l1, &c1, &l2, &c2);
    return range_text(c, l1, c1, l2, c2);
}

static void pasted(const char *text, void *data);

/* a middle click: the selection goes in where it was clicked, whatever was selected stays text */
static void pasted_mid(const char *text, void *data)
{
    Code *c = data;
    if (!text)
        return;
    int l = c->mid_l < c->n ? c->mid_l : c->n - 1;
    int col = c->mid_c <= c->len[l] ? c->mid_c : c->len[l];
    char *t = strdup(text);                 /* the text may be our own: taken before anything moves */
    move_to(c, l, col, 0);
    c->want = column(c, c->cl, c->cc);
    pasted(t, c);
    free(t);
}

static void pasted(const char *text, void *data)
{
    Code *c = data;
    if (!text)
        return;
    /* \r\n from elsewhere: plain \n */
    char *t = strdup(text), *o = t;
    for (const char *p = text; *p; p++)
        if (*p != '\r')
            *o++ = *p;
    *o = 0;
    insert_here(c, t, 0);
    free(t);
}

static int key(SxWidget *w, KeySym ks, const char *text, unsigned state)
{
    Code *c = (Code *) w;
    int ctrl = state & ControlMask, shift = state & ShiftMask;
    int r = rows(c);
    if ((state & Mod1Mask) && !ctrl && (ks == XK_Up || ks == XK_Down)) {   /* Alt+↑↓: the lines move */
        move_lines(c, ks == XK_Down);
        return 1;
    }
    if (text && (text[0] == '}' || text[0] == ')' || text[0] == ']') && !text[1] && !has_sel(c) &&
        indent_of(c, c->cl) == c->cc && c->cc > 0) {    /* a closer on an empty line: one step out */
        int k = c->line[c->cl][c->cc - 1] == '\t' ? 1 : c->tab;
        int n = 0;
        while (n < k && n < c->cc && c->line[c->cl][c->cc - 1 - n] == (k == 1 ? '\t' : ' '))
            n++;
        if (n)
            do_delete(c, c->cl, c->cc - n, c->cl, c->cc, 0);
    }
    switch (ks) {
    case XK_Left:
        if (has_sel(c) && !shift) {
            int l1, c1, l2, c2;
            sel_range(c, &l1, &c1, &l2, &c2);
            move_to(c, l1, c1, 0);
        } else if (ctrl) {
            int l = c->cl, i = c->cc;
            if (i == 0 && l > 0)
                l--, i = c->len[l];
            while (i > 0 && !word_ch((unsigned char) c->line[l][i - 1]))
                i--;
            while (i > 0 && word_ch((unsigned char) c->line[l][i - 1]))
                i--;
            move_to(c, l, i, shift);
        } else if (c->cc > 0) {
            move_to(c, c->cl, prev_char(c, c->cl, c->cc), shift);
        } else if (c->cl > 0) {
            move_to(c, c->cl - 1, c->len[c->cl - 1], shift);
        }
        c->want = column(c, c->cl, c->cc);
        return 1;
    case XK_Right:
        if (has_sel(c) && !shift) {
            int l1, c1, l2, c2;
            sel_range(c, &l1, &c1, &l2, &c2);
            move_to(c, l2, c2, 0);
        } else if (ctrl) {
            int l = c->cl, i = c->cc;
            if (i == c->len[l] && l + 1 < c->n)
                l++, i = 0;
            while (i < c->len[l] && !word_ch((unsigned char) c->line[l][i]))
                i++;
            while (i < c->len[l] && word_ch((unsigned char) c->line[l][i]))
                i++;
            move_to(c, l, i, shift);
        } else if (c->cc < c->len[c->cl]) {
            move_to(c, c->cl, next_char(c, c->cl, c->cc), shift);
        } else if (c->cl + 1 < c->n) {
            move_to(c, c->cl + 1, 0, shift);
        }
        c->want = column(c, c->cl, c->cc);
        return 1;
    case XK_Up:
    case XK_Down:
    case XK_Page_Up:
    case XK_Page_Down: {
        int d = ks == XK_Up ? -1 : ks == XK_Down ? 1 : ks == XK_Page_Up ? -(r - 1) : r - 1;
        if (c->wrap && (ks == XK_Up || ks == XK_Down)) {   /* a row up or down, inside a long line too */
            int st[MAX_ROWS], n = row_starts(c, c->cl, st), row, x, l = c->cl, tr;
            col_row(st, n, column(c, c->cl, c->cc), &row, &x);
            x = c->want - st[row] >= 0 ? c->want - st[row] : x;     /* the column it wants, in its row */
            if (d < 0 && row > 0)
                tr = row - 1;
            else if (d > 0 && row < n - 1)
                tr = row + 1;
            else if (d < 0 && l > 0)
                l--, n = row_starts(c, l, st), tr = n - 1;
            else if (d > 0 && l + 1 < c->n)
                l++, n = row_starts(c, l, st), tr = 0;
            else
                return 1;
            int end = tr + 1 < n ? st[tr + 1] - 1 : 1 << 30, want = st[tr] + x;
            move_to(c, l, byte_at(c, l, want > end ? end : want), shift);
            c->want = st[tr] + x;
            return 1;
        }
        if (c->wrap) {                  /* a page of rows: the view and the cursor go down as far */
            int st[MAX_ROWS], n = row_starts(c, c->cl, st), row, x, all = all_rows(c);
            col_row(st, n, column(c, c->cl, c->cc), &row, &x);
            x = c->want - st[row] >= 0 ? c->want - st[row] : x;
            int at = row, to;
            for (int l = 0; l < c->cl; l++)
                at += line_rows(c, l);
            to = view_row(c) + d;
            if (to > all - r)
                to = all - r;
            view_to(c, to < 0 ? 0 : to);
            at += d;
            if (at >= all)
                at = all - 1;
            int l, tr;
            row_line(c, at, &l, &tr);
            n = row_starts(c, l, st);
            int end = tr + 1 < n ? st[tr + 1] - 1 : 1 << 30, want = st[tr] + x;
            move_to(c, l, byte_at(c, l, want > end ? end : want), shift);
            c->want = st[tr] + x;
            return 1;
        }
        int l = c->cl + d;
        if (l < 0)
            l = 0;
        if (l >= c->n)
            l = c->n - 1;
        if (ks == XK_Page_Up || ks == XK_Page_Down) {
            c->top_row = 0;
            c->top += d;
            if (c->top > c->n - r)
                c->top = c->n - r;
            if (c->top < 0)
                c->top = 0;
        }
        move_to(c, l, byte_at(c, l, c->want), shift);
        return 1;
    }
    case XK_Home:
        if (ctrl) {
            move_to(c, 0, 0, shift);
        } else {
            int k = 0;                      /* the first non-blank; then the very start */
            while (k < c->len[c->cl] && (c->line[c->cl][k] == ' ' || c->line[c->cl][k] == '\t'))
                k++;
            move_to(c, c->cl, c->cc == k ? 0 : k, shift);
        }
        c->want = column(c, c->cl, c->cc);
        return 1;
    case XK_End:
        if (ctrl)
            move_to(c, c->n - 1, c->len[c->n - 1], shift);
        else
            move_to(c, c->cl, c->len[c->cl], shift);
        c->want = column(c, c->cl, c->cc);
        return 1;
    case XK_BackSpace:
        if (has_sel(c)) {
            delete_sel(c);
        } else if (c->cc > 0) {
            do_delete(c, c->cl, prev_char(c, c->cl, c->cc), c->cl, c->cc, 2);
        } else if (c->cl > 0) {
            int pl = c->cl - 1;
            do_delete(c, pl, c->len[pl], c->cl, 0, 2);
        }
        c->want = column(c, c->cl, c->cc);
        follow(c);
        return 1;
    case XK_Delete:
        if (has_sel(c))
            delete_sel(c);
        else if (c->cc < c->len[c->cl])
            do_delete(c, c->cl, c->cc, c->cl, next_char(c, c->cl, c->cc), 3);
        else if (c->cl + 1 < c->n)
            do_delete(c, c->cl, c->cc, c->cl + 1, 0, 3);
        follow(c);
        return 1;
    case XK_Return:
    case XK_KP_Enter: {
        /* the new line starts as indented as this one */
        char ind[256] = "\n";
        int k = 0;
        while (k < c->len[c->cl] && k < 200 && (c->line[c->cl][k] == ' ' || c->line[c->cl][k] == '\t'))
            ind[1 + k] = c->line[c->cl][k], k++;
        ind[1 + k] = 0;
        /* after { ( [ (or Python's :) one step further in; between {} the } goes to a line of its own */
        int b = c->cc;
        while (b > 0 && (c->line[c->cl][b - 1] == ' ' || c->line[c->cl][b - 1] == '\t'))
            b--;
        char last = b > 0 ? c->line[c->cl][b - 1] : 0, next = c->cc < c->len[c->cl] ? c->line[c->cl][c->cc] : 0;
        if (!has_sel(c) && (strchr("{([", last) && last ? 1 : (c->lang == L_PYTHON && last == ':'))) {
            char unit[20], more[512];
            indent_unit(c, unit, sizeof unit);
            int closer = (last == '{' && next == '}') || (last == '(' && next == ')') || (last == '[' && next == ']');
            snprintf(more, sizeof more, "%s%s%s", ind, unit, closer ? ind : "");
            int at_l = c->cl;
            insert_here(c, more, 0);
            if (closer) {               /* the cursor on the middle line, the closer below */
                c->cl = c->al = at_l + 1;
                c->cc = c->ac = c->len[c->cl];
            }
        } else {
            insert_here(c, ind, 0);
        }
        c->want = column(c, c->cl, c->cc);
        return 1;
    }
    case XK_Tab:
    case XK_ISO_Left_Tab:
        if (has_sel(c) && c->al != c->cl) {
            indent_lines(c, ks == XK_ISO_Left_Tab || shift);
        } else if (ks == XK_ISO_Left_Tab || shift) {
            int a = c->al;
            c->al = c->cl;
            indent_lines(c, 1);
            (void) a;
        } else if (c->spaces) {
            char sp[64];
            int col = column(c, c->cl, c->cc), k = c->tab - col % c->tab;
            memset(sp, ' ', (size_t) k);
            sp[k] = 0;
            insert_here(c, sp, 1);
        } else {
            insert_here(c, "\t", 1);
        }
        c->want = column(c, c->cl, c->cc);
        return 1;
    }
    if (ctrl) {
        switch (ks) {
        case XK_a:
        case XK_A:
            c->al = 0, c->ac = 0;
            move_to(c, c->n - 1, c->len[c->n - 1], 1);
            return 1;
        case XK_c:
        case XK_C:
            copy_sel(c);
            return 1;
        case XK_x:
        case XK_X:
            copy_sel(c);
            if (has_sel(c))
                delete_sel(c);
            follow(c);
            return 1;
        case XK_v:
        case XK_V:
            sx_clip_get(w->win->app, pasted, c);
            return 1;
        case XK_z:
        case XK_Z:
            undo_redo(c, shift);
            follow(c);
            return 1;
        case XK_y:
        case XK_Y:
            undo_redo(c, 1);
            follow(c);
            return 1;
        case XK_slash:
        case XK_KP_Divide:
        case XK_numbersign:                 /* Ctrl+# too (Ctrl+/ is Ctrl+Shift+7 on German keyboards) */
            toggle_comment(c);
            follow(c);
            return 1;
        case XK_d:
        case XK_D:
            duplicate_lines(c);
            return 1;
        }
        return 0;                           /* Ctrl+S, Ctrl+F …: the program's */
    }
    if (text && *text && (unsigned char) text[0] >= 0x20 && text[0] != 0x7f) {
        insert_here(c, text, 1);
        c->want = column(c, c->cl, c->cc);
        return 1;
    }
    return 0;
}

/* ---- the mouse ---- */
static void place_at(Code *c, int x, int y, int *l, int *col)
{
    if (c->wrap) {                      /* which line's which row */
        int row = (c->lh ? y / c->lh : 0) + c->top_row, ln = c->top, st[MAX_ROWS], n;
        while (ln < c->n - 1 && row >= line_rows(c, ln))
            row -= line_rows(c, ln++);
        *l = ln;
        n = row_starts(c, ln, st);
        if (row >= n)
            row = n - 1;
        int xc = (x - gutter(c) + c->cw / 2) / (c->cw ? c->cw : 1);
        if (xc < 0)
            xc = 0;
        int end = row + 1 < n ? st[row + 1] - 1 : 1 << 30;   /* not past its row's end */
        int want = st[row] + xc;
        *col = byte_at(c, ln, want > end ? end : want);
        return;
    }
    *l = c->top + (c->lh ? y / c->lh : 0);
    if (*l >= c->n)
        *l = c->n - 1;
    if (*l < 0)
        *l = 0;
    int want = (x - gutter(c) + c->left + c->cw / 2) / (c->cw ? c->cw : 1);
    *col = byte_at(c, *l, want < 0 ? 0 : want);
}

static void press(SxWidget *w, int x, int y, int button)
{
    Code *c = (Code *) w;
    if (button == 2) {                      /* middle click: the selection (PRIMARY) goes in here */
        if (sb_shown(c) && x >= w->w - sb_width(w))
            return;
        place_at(c, x, y, &c->mid_l, &c->mid_c);
        sx_window_focus(w->win, w);
        sx_primary_get(w->win->app, pasted_mid, c);   /* the text first: it may be our own selection */
        return;
    }
    if (button != 1)
        return;
    if (sb_shown(c) && x >= w->w - sb_width(w)) {   /* the scroll bar */
        int ty, th;
        sb_thumb(c, &ty, &th);
        c->sb_drag = 1;
        c->sb_grab = y >= ty && y < ty + th ? y - ty : th / 2;   /* beside it: it jumps there */
        sb_to(c, y - c->sb_grab);
        sx_widget_redraw(w);
        return;
    }
    struct timeval now;
    gettimeofday(&now, NULL);
    long ms = (now.tv_sec - c->last_click.tv_sec) * 1000 + (now.tv_usec - c->last_click.tv_usec) / 1000;
    c->clicks = ms < 400 ? c->clicks % 3 + 1 : 1;
    c->last_click = now;
    int l, col;
    place_at(c, x, y, &l, &col);
    sx_window_focus(w->win, w);
    if (c->clicks == 2) {                   /* a word */
        int a = col, b = col;
        while (a > 0 && word_ch((unsigned char) c->line[l][a - 1]))
            a--;
        while (b < c->len[l] && word_ch((unsigned char) c->line[l][b]))
            b++;
        c->al = l, c->ac = a;
        move_to(c, l, b, 1);
    } else if (c->clicks == 3) {            /* the line */
        c->al = l, c->ac = 0;
        if (l + 1 < c->n)
            move_to(c, l + 1, 0, 1);
        else
            move_to(c, l, c->len[l], 1);
    } else {
        int shift = 0;
        Window r, ch;
        int rx, ry, wx, wy;
        unsigned mask = 0;
        XQueryPointer(w->win->app->dpy, w->win->win, &r, &ch, &rx, &ry, &wx, &wy, &mask);
        shift = (mask & ShiftMask) != 0;
        move_to(c, l, col, shift);
    }
    c->want = column(c, c->cl, c->cc);
}

static void drag(SxWidget *w, int x, int y)
{
    Code *c = (Code *) w;
    if (c->sb_drag) {
        sb_to(c, y - c->sb_grab);
        return;
    }
    if (c->clicks != 1)
        return;
    int l, col;
    place_at(c, x, y, &l, &col);
    move_to(c, l, col, 1);
    c->want = column(c, c->cl, c->cc);
}

static void release(SxWidget *w, int x, int y, int inside)
{
    (void) x; (void) y; (void) inside;
    Code *c = (Code *) w;
    if (c->sb_drag) {
        c->sb_drag = 0;
        sx_widget_redraw(w);
    }
}

static int scroll(SxWidget *w, int x, int y, int dir)
{
    (void) x; (void) y;
    Code *c = (Code *) w;
    int was = view_row(c), to = was + dir * 3, n = all_rows(c);
    if (to > n - rows(c) / 2)
        to = n - rows(c) / 2;
    if (to < 0)
        to = 0;
    view_to(c, to);
    sx_widget_redraw(w);
    return to != was;
}

static void size(SxWidget *w, int *width, int *height)
{
    Code *c = (Code *) w;
    *width = 80 * c->cw;
    *height = 20 * c->lh;
}

static void destroy(SxWidget *w)
{
    Code *c = (Code *) w;
    free(c->marks);
    sx_primary_release(w);                  /* also a paste still on its way here goes nowhere */
    for (int i = 0; i < c->n; i++)
        free(c->line[i]);
    free(c->line);
    free(c->len);
    free(c->cap);
    free(c->state);
    for (int i = 0; i < c->n_undo; i++)
        free(c->undo[i].text);
    for (int i = 0; i < c->n_redo; i++)
        free(c->redo[i].text);
    free(c->undo);
    free(c->redo);
}

static const SxClass CODE = { .name = "code", .paint = paint, .size = size, .press = press, .drag = drag, .release = release,
                              .key = key, .destroy = destroy, .scroll = scroll, .swipe = 1 };

/* ---- the program's side ---- */
SxWidget *sx_code_new(SxWindow *win)
{
    Code *c = calloc(1, sizeof *c);
    if (c)
        c->cur_mark = -1;               /* no mark is the current one */
    c->base.cls = &CODE;
    c->base.visible = 1;
    c->base.focusable = 1;
    SxApp *a = win->app;
    const char *mono = sx_theme_get("font-mono");
    c->font = sx_font_open(a, mono && *mono ? mono : "monospace:size=11");
    if (!c->font)
        c->font = a->font;
    c->cw = sx_text_measure(a, c->font, "M", 1);
    if (c->cw < 1)
        c->cw = 8;
    c->lh = c->font->height + sx_px(a, 2);
    c->tab = 4;
    c->spaces = 1;
    reserve(c, 1);
    c->n = 1;
    c->line[0] = NULL;
    c->cap[0] = 0;
    line_room(c, 0, 0);
    c->line[0][0] = 0;
    c->len[0] = 0;
    sx_window_add(win, &c->base);
    return &c->base;
}

void sx_code_set(SxWidget *w, const char *text)
{
    Code *c = (Code *) w;
    c->n_marks = 0;                     /* a new text: its marks are set anew */
    c->cur_mark = -1;
    for (int i = 0; i < c->n; i++)
        free(c->line[i]);
    c->n = 0;
    int lines = 1;
    for (const char *p = text; *p; p++)
        lines += *p == '\n';
    reserve(c, lines);
    const char *p = text;
    for (;;) {
        const char *nl = strchr(p, '\n');
        int k = nl ? (int) (nl - p) : (int) strlen(p);
        if (k && p[k - 1] == '\r')
            k--;
        c->line[c->n] = NULL;
        c->cap[c->n] = 0;
        set_line(c, c->n, p, k);
        c->n++;
        if (!nl)
            break;
        p = nl + 1;
    }
    for (int i = 0; i < c->n_undo; i++)
        free(c->undo[i].text);
    c->n_undo = 0;
    clear_redo(c);
    c->cl = c->cc = c->al = c->ac = c->top = c->top_row = c->left = c->want = 0;
    c->state_ok = 0;
    c->modified = 0;
    c->saved_at = 0;                    /* as read: this is how it is on the disk */
    sx_widget_redraw(w);
}

/* the text anew (changed on the disk by someone else): the cursor and the view stay where they were,
 * as near as the new text allows */
void sx_code_reload(SxWidget *w, const char *text)
{
    Code *c = (Code *) w;
    int cl = c->cl, cc = c->cc, top = c->top, left = c->left;
    sx_code_set(w, text);
    c->cl = cl < c->n ? cl : c->n - 1;
    c->cc = cc < c->len[c->cl] ? cc : c->len[c->cl];
    while (c->cc > 0 && ((unsigned char) c->line[c->cl][c->cc] & 0xc0) == 0x80)
        c->cc--;                            /* the start of a character */
    c->al = c->cl, c->ac = c->cc;
    c->top = top < c->n ? top : 0;
    c->top_row = 0;
    c->left = left;
    c->want = column(c, c->cl, c->cc);
    sx_widget_redraw(w);
}

char *sx_code_get(SxWidget *w)
{
    Code *c = (Code *) w;
    return range_text(c, 0, 0, c->n - 1, c->len[c->n - 1]);
}

void sx_code_lang(SxWidget *w, const char *filename)
{
    Code *c = (Code *) w;
    const char *b = strrchr(filename, '/') ? strrchr(filename, '/') + 1 : filename, *e = strrchr(b, '.');
    static const struct { const char *ext; int lang; } BY[] = {
        { "c", L_C }, { "h", L_C }, { "cc", L_C }, { "cpp", L_C }, { "hpp", L_C },
        { "sh", L_SHELL }, { "bash", L_SHELL }, { "zsh", L_SHELL }, { "py", L_PYTHON }, { "php", L_PHP },
        { "js", L_JS }, { "mjs", L_JS }, { "ts", L_JS }, { "json", L_JSON }, { "css", L_CSS },
        { "html", L_HTML }, { "htm", L_HTML }, { "xml", L_HTML }, { "svg", L_HTML }, { "lua", L_LUA },
        { "md", L_MARKDOWN }, { "diff", L_DIFF }, { "patch", L_DIFF }, { "conf", L_CONF }, { "ini", L_CONF }, { "toml", L_CONF }, { "cfg", L_CONF },
        { "build", L_PYTHON }, { "txt", L_NONE },
        { "SlackBuild", L_SHELL }, { "info", L_SHELL }, { "pl", L_PERL }, { "pm", L_PERL }, { "yml", L_YAML },
        { "yaml", L_YAML }, { "sql", L_SQL }, { "rs", L_RUST }, { "go", L_GO }, { "tsx", L_JS }, { "jsx", L_JS },
    };
    c->lang = L_NONE;
    for (size_t i = 0; e && i < sizeof BY / sizeof BY[0]; i++)
        if (!strcasecmp(e + 1, BY[i].ext))
            c->lang = BY[i].lang;
    if (!e && (!strncmp(b, "rc.", 3) || !strcmp(b, "Makefile")))
        c->lang = L_SHELL;
    if (!strcmp(b, "meson.build"))
        c->lang = L_PYTHON;
    if (!strcmp(b, "slack-desc") || !strcmp(b, "doinst.sh") || !strcmp(b, "douninst.sh") || !strcmp(b, "PKGBUILD"))
        c->lang = L_SHELL;              /* Slackware's (and Arch's) package files are shell */
    /* a script without an ending: its first line says */
    if (c->lang == L_NONE && c->n && !strncmp(c->line[0], "#!", 2))
        c->lang = strstr(c->line[0], "python") ? L_PYTHON : strstr(c->line[0], "php") ? L_PHP
                : strstr(c->line[0], "perl") ? L_PERL : strstr(c->line[0], "lua") ? L_LUA : L_SHELL;
    c->state_ok = 0;
    sx_widget_redraw(w);
}

int sx_code_modified(SxWidget *w)
{
    Code *c = (Code *) w;               /* undone back to how it was saved: not changed */
    return c->modified && c->n_undo != c->saved_at;
}

void sx_code_saved(SxWidget *w)
{
    ((Code *) w)->modified = 0;
    ((Code *) w)->saved_at = ((Code *) w)->n_undo;
}

void sx_code_tabs(SxWidget *w, int width, int spaces)
{
    Code *c = (Code *) w;
    c->tab = width > 0 && width <= 16 ? width : 4;
    c->spaces = spaces;
    sx_widget_redraw(w);
}

void sx_code_cursor(SxWidget *w, int *line, int *col)
{
    Code *c = (Code *) w;
    *line = c->cl + 1;
    *col = column(c, c->cl, c->cc) + 1;
}

void sx_code_goto(SxWidget *w, int line)
{
    Code *c = (Code *) w;
    if (line < 1)
        line = 1;
    if (line > c->n)
        line = c->n;
    move_to(c, line - 1, 0, 0);
    c->top = c->cl - rows(c) / 3 < 0 ? 0 : c->cl - rows(c) / 3;
    c->top_row = 0;
    c->want = 0;
}

/* the next (or previous) place of needle from the cursor, selected; 0 none (it wraps round once) */
int sx_code_find(SxWidget *w, const char *needle, int back)
{
    Code *c = (Code *) w;
    int nl = (int) strlen(needle);
    if (!nl)
        return 0;
    int l1, c1, l2, c2;
    sel_range(c, &l1, &c1, &l2, &c2);
    for (int pass = 0; pass <= c->n; pass++) {
        int l = back ? (l1 - pass + 2 * c->n) % c->n : (l2 + pass) % c->n;
        const char *s = c->line[l];
        const char *hit = NULL;
        if (!back) {
            int from = pass == 0 ? c2 : 0;
            hit = strcasestr(s + from, needle);
        } else {
            int limit = pass == 0 ? c1 : c->len[l];
            for (const char *p = strcasestr(s, needle); p && p - s + nl <= limit; p = strcasestr(p + 1, needle))
                hit = p;
        }
        if (hit) {
            c->al = l, c->ac = (int) (hit - s);
            move_to(c, l, (int) (hit - s) + nl, 1);
            if (c->cl < c->top || c->cl >= c->top + rows(c)) {
                c->top = c->cl - rows(c) / 3 < 0 ? 0 : c->cl - rows(c) / 3;
                c->top_row = 0;
                follow(c);              /* wrapping: the found text really in view */
            }
            return 1;
        }
    }
    return 0;
}

/* Replace (slynxedit's Ctrl+H): the selection, when it's what's searched for, becomes repl, then on
 * to the next one; 1 if one was replaced. One undo step each. */
int sx_code_replace(SxWidget *w, const char *needle, const char *repl)
{
    Code *c = (Code *) w;
    int replaced = 0;
    if (*needle && has_sel(c)) {
        int l1, c1, l2, c2;
        sel_range(c, &l1, &c1, &l2, &c2);
        char *t = range_text(c, l1, c1, l2, c2);
        if (t && !strcasecmp(t, needle)) {
            c->last_kind = 0;
            do_delete(c, l1, c1, l2, c2, 98);
            do_insert(c, c->cl, c->cc, repl, 98);
            c->last_kind = 0;
            replaced = 1;
        }
        free(t);
    }
    sx_code_find(w, needle, 0);
    sx_widget_redraw(w);
    return replaced;
}

/* every one, from the top: how many; all of them one undo step */
int sx_code_replace_all(SxWidget *w, const char *needle, const char *repl)
{
    Code *c = (Code *) w;
    int nl = (int) strlen(needle), rl = (int) strlen(repl), n = 0;
    if (!nl)
        return 0;
    c->last_kind = 0;
    for (int l = 0; l < c->n; l++)
        for (int col = 0;;) {
            const char *hit = strcasestr(c->line[l] + col, needle);
            if (!hit)
                break;
            int at = (int) (hit - c->line[l]);
            do_delete(c, l, at, l, at + nl, 97);
            if (rl)
                do_insert(c, l, at, repl, 97);
            col = at + rl;
            n++;
        }
    c->last_kind = 0;
    c->al = c->cl, c->ac = c->cc;
    follow(c);
    sx_widget_redraw(w);
    return n;
}

/* bytes from … to of its text replaced by text (one undo step; marks move along) */
void sx_code_replace_bytes(SxWidget *w, size_t from, size_t to, const char *text)
{
    Code *c = (Code *) w;
    int l1 = 0, l2;
    size_t o = 0;
    while (l1 < c->n - 1 && o + (size_t) c->len[l1] + 1 <= from)
        o += (size_t) c->len[l1++] + 1;
    int c1 = (int) (from - o) < c->len[l1] ? (int) (from - o) : c->len[l1];
    l2 = l1;
    while (l2 < c->n - 1 && o + (size_t) c->len[l2] + 1 <= to)
        o += (size_t) c->len[l2++] + 1;
    int c2 = (int) (to - o) < c->len[l2] ? (int) (to - o) : c->len[l2];
    c->last_kind = 0;
    if (l1 != l2 || c1 != c2)
        do_delete(c, l1, c1, l2, c2, 96);
    if (text && *text)
        do_insert(c, l1, c1, text, 96);
    c->last_kind = 0;
    c->al = c->cl, c->ac = c->cc;
    follow(c);
    sx_widget_redraw(w);
}

int sx_code_lines(SxWidget *w)
{
    return ((Code *) w)->n;
}

/* spaces as ·, tabs as → (slynxedit: a setting) */
void sx_code_show_space(SxWidget *w, int on)
{
    ((Code *) w)->show_ws = on;
    sx_widget_redraw(w);
}

/* bigger or smaller than the theme's font-mono, in points (Ctrl+plus / minus in slynxedit) */
void sx_code_zoom(SxWidget *w, int points)
{
    Code *c = (Code *) w;
    SxApp *a = w->win->app;
    const char *mono = sx_theme_get("font-mono");
    char spec[300];
    snprintf(spec, sizeof spec, "%s", mono && *mono ? mono : "monospace:size=11");
    double size = 11;
    char *sz = strstr(spec, ":size=");
    if (sz) {
        size = atof(sz + 6);
        char *end = strchr(sz + 1, ':');
        memmove(sz, end ? end : sz + strlen(sz), strlen(end ? end : sz + strlen(sz)) + 1);
    }
    double want = size + points;
    if (want < 6)
        want = 6;
    if (want > 48)
        want = 48;
    c->zoom = (int) (want - size);
    snprintf(spec + strlen(spec), sizeof spec - strlen(spec), ":size=%g", want);
    XftFont *f = sx_font_open(a, spec);
    if (!f)
        return;
    c->font = f;
    c->cw = sx_text_measure(a, c->font, "M", 1);
    if (c->cw < 1)
        c->cw = 8;
    c->lh = c->font->height + sx_px(a, 2);
    follow(c);
    sx_widget_redraw(w);
}

/* spaces and tabs at the lines' ends taken away (one undo step); how many lines changed */
int sx_code_trim(SxWidget *w)
{
    Code *c = (Code *) w;
    int changed_lines = 0, began = 0;
    for (int l = 0; l < c->n; l++) {
        int e = c->len[l];
        while (e > 0 && (c->line[l][e - 1] == ' ' || c->line[l][e - 1] == '\t'))
            e--;
        if (e == c->len[l])
            continue;
        if (!began) {
            grp_begin(c);
            began = 1;
        }
        grp_del(c, l, e, l, c->len[l]);
        changed_lines++;
    }
    if (began) {
        if (c->cc > c->len[c->cl])
            c->cc = c->len[c->cl];
        if (c->al >= c->n)
            c->al = c->n - 1;
        if (c->ac > c->len[c->al])
            c->ac = c->len[c->al];
        changed(c);
    }
    return changed_lines;
}

/* marks: ranges of the text shown otherwise (old, new, a note), moved along with every edit */
void sx_code_marks(SxWidget *w, const SxCodeMark *marks, int n)
{
    Code *c = (Code *) w;
    if (n > c->cap_marks) {
        SxCodeMark *t = realloc(c->marks, sizeof *t * (size_t) n);
        if (!t)
            return;
        c->marks = t;
        c->cap_marks = n;
    }
    if (n)
        memcpy(c->marks, marks, sizeof *marks * (size_t) n);
    c->n_marks = n;
    if (c->cur_mark >= n)
        c->cur_mark = -1;
    sx_widget_redraw(w);
}

int sx_code_marks_get(SxWidget *w, SxCodeMark *out, int max)
{
    Code *c = (Code *) w;
    int n = c->n_marks < max ? c->n_marks : max;
    if (n > 0)
        memcpy(out, c->marks, sizeof *out * (size_t) n);
    return c->n_marks;
}

void sx_code_mark_current(SxWidget *w, int i)
{
    Code *c = (Code *) w;
    c->cur_mark = i;
    sx_widget_redraw(w);
}

/* bytes from … to of its text selected (from == to: the cursor there), in view */
void sx_code_select_bytes(SxWidget *w, size_t from, size_t to)
{
    Code *c = (Code *) w;
    int l = 0;
    size_t o = 0;
    while (l < c->n - 1 && o + (size_t) c->len[l] + 1 <= from)
        o += (size_t) c->len[l++] + 1;
    c->al = l;
    c->ac = (int) (from - o) < c->len[l] ? (int) (from - o) : c->len[l];
    int l2 = l;
    size_t o2 = o;
    while (l2 < c->n - 1 && o2 + (size_t) c->len[l2] + 1 <= to)
        o2 += (size_t) c->len[l2++] + 1;
    int col = (int) (to - o2) < c->len[l2] ? (int) (to - o2) : c->len[l2];
    move_to(c, l2, col, 1);
    c->want = column(c, c->cl, c->cc);
    sx_widget_redraw(w);
}

/* the selection as byte places in sx_code_get's text: 1 there is one; 0 none (both: the cursor) */
int sx_code_selection(SxWidget *w, size_t *from, size_t *to)
{
    Code *c = (Code *) w;
    int l1, c1, l2, c2;
    sel_range(c, &l1, &c1, &l2, &c2);
    size_t a = 0, b = 0;
    for (int l = 0; l < c->n; l++) {
        if (l < l1)
            a += (size_t) c->len[l] + 1;
        if (l < l2)
            b += (size_t) c->len[l] + 1;
    }
    *from = a + (size_t) c1;
    *to = b + (size_t) c2;
    if (!has_sel(c)) {                  /* the cursor */
        size_t k = 0;
        for (int l = 0; l < c->cl; l++)
            k += (size_t) c->len[l] + 1;
        *from = *to = k + (size_t) c->cc;
        return 0;
    }
    return 1;
}

/* long lines go on in the next row (no sideways scrolling) */
void sx_code_wrap(SxWidget *w, int on)
{
    Code *c = (Code *) w;
    c->wrap = on;
    c->top_row = 0;
    if (on)
        c->left = 0;
    follow(c);
    sx_widget_redraw(w);
}
