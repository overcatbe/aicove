/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Markdown in an answer's bubble. What models write: **bold**, *italic*, ***both***, `code`,
 * ~~struck~~, [links](…) (their words, in the accent colour), # headings, - and 1. lists (the
 * text hangs after the mark), > quotes, ``` code blocks ```, --- rules. The marks go, the words stay;
 * a mark that isn't closed (yet: an answer streaming in) is just a character. Laid out at a width:
 * words wrap across styles; a word wider than the bubble is cut between characters. Copy keeps the
 * text as it came (with its marks). */
#define _GNU_SOURCE
#include "md.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

enum { ST_B = 1, ST_I = 2, ST_CODE = 4, ST_HEAD = 8, ST_LINK = 16, ST_STRIKE = 32, ST_DIM = 64, ST_H1 = 128 };
enum { MD_TEXT, MD_CODE, MD_RULE, MD_QUOTE };

/* ---- fonts ---- */
static void fonts_ready(SxApp *a, MdFonts *f)
{
    if (f->serial == a->theme_serial && f->code)
        return;
    md_fonts_free(a, f);
    f->serial = a->theme_serial;
    char spec[400];
    snprintf(spec, sizeof spec, "%s:slant=italic", a->theme.font);
    f->italic = sx_font_open(a, spec);
    snprintf(spec, sizeof spec, "%s:weight=bold:slant=italic", a->theme.font);
    f->bold_italic = sx_font_open(a, spec);
    const char *mono = sx_theme_get("font-mono");
    f->code = sx_font_open(a, mono && *mono ? mono : "monospace");
}

void md_fonts_free(SxApp *a, MdFonts *f)
{
    XftFont *all[] = { f->italic, f->bold_italic, f->code };
    for (int i = 0; i < 3; i++)
        if (all[i])
            XftFontClose(a->dpy, all[i]);
    f->italic = f->bold_italic = f->code = NULL;
}

static XftFont *font_of(SxApp *a, MdFonts *f, int st)
{
    if (st & ST_CODE)
        return f->code ? f->code : a->font;
    if (st & ST_H1)
        return a->font_heading;
    int b = st & (ST_B | ST_HEAD), i = st & ST_I;
    if (b && i)
        return f->bold_italic ? f->bold_italic : a->font_bold;
    if (b)
        return a->font_bold;
    if (i)
        return f->italic ? f->italic : a->font;
    return a->font;
}

/* ---- the text without its marks, in runs of one style ---- */
typedef struct {
    int s, n;
    unsigned char st;
} Run;

static Run *RUNS;
static int NRUNS, RUNCAP;
static int NO_MERGE;                /* the next piece starts a run of its own (after a list's mark) */
static int NEW_PIECE;               /* the next piece doesn't join the one before (x jumped) */

static void shown_put(MdLayout *l, const char *s, int n, int st)
{
    if (n <= 0)
        return;
    if (l->shown_len + n + 1 > l->shown_cap) {
        int cap = l->shown_cap ? l->shown_cap : 256;
        while (cap < l->shown_len + n + 1)
            cap *= 2;
        char *t = realloc(l->shown, (size_t) cap);
        if (!t)
            return;
        l->shown = t;
        l->shown_cap = cap;
    }
    memcpy(l->shown + l->shown_len, s, (size_t) n);
    if (NRUNS && !NO_MERGE && RUNS[NRUNS - 1].st == st && RUNS[NRUNS - 1].s + RUNS[NRUNS - 1].n == l->shown_len) {
        RUNS[NRUNS - 1].n += n;
    } else {
        if (NRUNS == RUNCAP) {
            int cap = RUNCAP ? RUNCAP * 2 : 32;
            Run *t = realloc(RUNS, sizeof *t * (size_t) cap);
            if (!t)
                return;
            RUNS = t;
            RUNCAP = cap;
        }
        RUNS[NRUNS++] = (Run) { l->shown_len, n, (unsigned char) st };
    }
    NO_MERGE = 0;
    l->shown_len += n;
    l->shown[l->shown_len] = 0;
}

static int word_char(char c) { return isalnum((unsigned char) c) || ((unsigned char) c & 0x80); }

/* the closing mark (k times ch) for one opened at s[i]: its place, or -1 */
static int closing(const char *s, int n, int from, char ch, int k)
{
    for (int j = from; j + k <= n; j++) {
        if (s[j] == '\\') {
            j++;
            continue;
        }
        if (s[j] == '`') {          /* code inside: skipped whole */
            const char *e = memchr(s + j + 1, '`', (size_t) (n - j - 1));
            if (e)
                j = (int) (e - s);
            continue;
        }
        int run = 0;
        while (j + run < n && s[j + run] == ch)
            run++;
        if (run == k && j > from && s[j - 1] != ' ' && (ch != '_' || j + k >= n || !word_char(s[j + k])))
            return j;
        if (run)
            j += run - 1;
    }
    return -1;
}

static void inline_md(MdLayout *l, const char *s, int n, int st)
{
    int i = 0, lit = 0;             /* lit: where the plain text not yet put began */
#define FLUSH(to) do { shown_put(l, s + lit, (to) - lit, st); } while (0)
    while (i < n) {
        char ch = s[i];
        if (ch == '\\' && i + 1 < n && ispunct((unsigned char) s[i + 1])) {
            FLUSH(i);
            lit = i + 1;
            i += 2;
            continue;
        }
        if (ch == '`') {
            const char *e = memchr(s + i + 1, '`', (size_t) (n - i - 1));
            if (e) {
                FLUSH(i);
                shown_put(l, s + i + 1, (int) (e - s) - i - 1, st | ST_CODE);
                i = lit = (int) (e - s) + 1;
                continue;
            }
        }
        if ((ch == '*' || ch == '_') && !(st & ST_CODE)) {
            int k = 0;
            while (i + k < n && s[i + k] == ch && k < 3)
                k++;
            int opens = i + k < n && s[i + k] != ' ' && (ch != '_' || i == 0 || !word_char(s[i - 1]));
            int e = opens ? closing(s, n, i + k, ch, k) : -1;
            if (e > i + k) {
                FLUSH(i);
                inline_md(l, s + i + k, e - i - k, st | (k == 1 ? ST_I : k == 2 ? ST_B : ST_B | ST_I));
                i = lit = e + k;
                continue;
            }
            i += k;
            continue;
        }
        if (ch == '~' && i + 1 < n && s[i + 1] == '~') {
            int e = closing(s, n, i + 2, '~', 2);
            if (e > i + 2) {
                FLUSH(i);
                inline_md(l, s + i + 2, e - i - 2, st | ST_STRIKE);
                i = lit = e + 2;
                continue;
            }
        }
        if (ch == '[') {            /* [words](address): the words */
            const char *close = memchr(s + i + 1, ']', (size_t) (n - i - 1));
            int c = close ? (int) (close - s) : -1;
            if (c > i + 1 && c + 1 < n && s[c + 1] == '(') {
                const char *paren = memchr(s + c + 2, ')', (size_t) (n - c - 2));
                if (paren) {
                    FLUSH(i);
                    inline_md(l, s + i + 1, c - i - 1, st | ST_LINK);
                    i = lit = (int) (paren - s) + 1;
                    continue;
                }
            }
        }
        i++;
    }
    FLUSH(n);
#undef FLUSH
}

/* ---- lines ---- */
static MdLine *new_line(MdLayout *l, int kind, int indent)
{
    if (l->nln == l->lncap) {
        int cap = l->lncap ? l->lncap * 2 : 16;
        MdLine *t = realloc(l->ln, sizeof *t * (size_t) cap);
        if (!t)
            return NULL;
        l->ln = t;
        l->lncap = cap;
    }
    MdLine *ln = &l->ln[l->nln++];
    memset(ln, 0, sizeof *ln);
    ln->kind = (unsigned char) kind;
    ln->indent = indent;
    return ln;
}

static void add_piece(MdLayout *l, int s, int n, int x, int st)
{
    if (n <= 0)
        return;
    MdPiece *last = l->npc ? &l->pc[l->npc - 1] : NULL;
    if (last && !NEW_PIECE && last->line == l->nln - 1 && last->style == st && last->s + last->n == s) {
        last->n += n;
        return;
    }
    if (l->npc == l->pccap) {
        int cap = l->pccap ? l->pccap * 2 : 64;
        MdPiece *t = realloc(l->pc, sizeof *t * (size_t) cap);
        if (!t)
            return;
        l->pc = t;
        l->pccap = cap;
    }
    NEW_PIECE = 0;
    l->pc[l->npc++] = (MdPiece) { s, n, x, l->nln - 1, (unsigned char) st };
}

static int next_char(const char *s, int i, int n)
{
    i++;
    while (i < n && ((unsigned char) s[i] & 0xC0) == 0x80)
        i++;
    return i;
}

/* the runs wrapped at room: the first line starts at x0, the others at hang; after run jump (a
 * list's mark; -1 none) the words go on at hang */
static void wrap_runs(SxApp *a, MdFonts *f, MdLayout *l, int jump, int kind, int indent, int x0, int hang,
                      int room)
{
    if (!new_line(l, kind, indent))
        return;
    int x = x0;
    for (int r = 0; r < NRUNS; r++) {
        if (r == jump + 1 && jump >= 0 && x < hang) {
            x = hang;
            NEW_PIECE = 1;
        }
        Run run = RUNS[r];
        XftFont *ft = font_of(a, f, run.st);
        int i = run.s, end = run.s + run.n;
        while (i < end) {           /* a word, with the spaces after it */
            int we = i;
            while (we < end && l->shown[we] == ' ')
                we++;
            while (we < end && l->shown[we] != ' ')
                we++;
            int sp = we;
            while (sp < end && l->shown[sp] == ' ')
                sp++;
            int ww = sx_text_measure(a, ft, l->shown + i, we - i);
            if (x + ww > room && x > hang && kind != MD_CODE) {     /* the next line */
                if (!new_line(l, kind, indent))
                    return;
                x = hang;
                while (i < we && l->shown[i] == ' ')
                    i++;
                ww = sx_text_measure(a, ft, l->shown + i, we - i);
            }
            if (x + ww > room && kind != MD_CODE) {      /* wider than all of it: cut */
                int k = i;
                while (k < we) {
                    int nk = next_char(l->shown, k, we);
                    if (x + sx_text_measure(a, ft, l->shown + i, nk - i) > room && k > i)
                        break;
                    k = nk;
                }
                add_piece(l, i, k - i, x, run.st);
                if (k < we) {
                    if (!new_line(l, kind, indent))
                        return;
                    x = hang;
                }
                i = k;
                continue;
            }
            add_piece(l, i, sp - i, x, run.st);
            x += sx_text_measure(a, ft, l->shown + i, sp - i);
            i = sp;
        }
    }
}

static int starts_list(const char *s, int n, int *mark_len, int *numbered)
{
    if (n >= 2 && (s[0] == '-' || s[0] == '*' || s[0] == '+') && s[1] == ' ') {
        *mark_len = 2;
        *numbered = 0;
        return 1;
    }
    int k = 0;
    while (k < n && k < 4 && isdigit((unsigned char) s[k]))
        k++;
    if (k && k + 1 < n && (s[k] == '.' || s[k] == ')') && s[k + 1] == ' ') {
        *mark_len = k + 2;
        *numbered = 1;
        return 1;
    }
    return 0;
}

static int is_rule(const char *s, int n)
{
    int c = 0;
    char ch = 0;
    for (int i = 0; i < n; i++) {
        if (s[i] == ' ')
            continue;
        if (s[i] != '-' && s[i] != '*' && s[i] != '_')
            return 0;
        if (ch && s[i] != ch)
            return 0;
        ch = s[i];
        c++;
    }
    return c >= 3;
}

void md_layout(SxApp *a, MdFonts *f, const char *text, int len, int room, MdLayout *l)
{
    fonts_ready(a, f);
    l->shown_len = l->npc = l->nln = 0;
    if (l->shown)
        l->shown[0] = 0;
    int in_code = 0, s = 0, em = sx_text_width(a, a->font, "M");
    while (s <= len) {
        const char *nl = memchr(text + s, '\n', (size_t) (len - s));
        int e = nl ? (int) (nl - text) : len, n = e - s;
        const char *line = text + s;
        int ind = 0;
        while (ind < n && ind < 3 && line[ind] == ' ')
            ind++;
        NRUNS = 0;
        if (n - ind >= 3 && !strncmp(line + ind, "```", 3)) {
            in_code = !in_code;     /* the fence itself isn't shown */
        } else if (in_code) {
            shown_put(l, line, n ? n : 0, ST_CODE);
            if (!n)
                shown_put(l, " ", 1, ST_CODE);
            wrap_runs(a, f, l, -1, MD_CODE, 0, 0, 0, room);
        } else if (!n || n == ind) {        /* an empty line: a little room */
            if (l->nln)
                new_line(l, MD_TEXT, 0)->h = -1;
        } else if (is_rule(line, n)) {
            new_line(l, MD_RULE, 0);
        } else if (line[ind] == '#') {
            int k = ind;
            while (k < n && line[k] == '#')
                k++;
            if (k - ind <= 6 && k < n && line[k] == ' ') {
                inline_md(l, line + k + 1, n - k - 1, (k - ind) <= 2 ? ST_H1 : ST_HEAD);
                wrap_runs(a, f, l, -1, MD_TEXT, 0, 0, 0, room);
            } else {
                inline_md(l, line, n, 0);
                wrap_runs(a, f, l, -1, MD_TEXT, 0, 0, 0, room);
            }
        } else if (line[ind] == '>') {
            int k = ind + 1;
            if (k < n && line[k] == ' ')
                k++;
            int q = em;             /* a bar and some room */
            inline_md(l, line + k, n - k, ST_DIM);
            wrap_runs(a, f, l, -1, MD_QUOTE, q, q, q, room);
        } else {
            int mark, numbered;
            int deep = 0;           /* a list inside a list: two spaces or more */
            while (deep < n && line[deep] == ' ')
                deep++;
            if (starts_list(line + deep, n - deep, &mark, &numbered)) {
                int base = deep ? em * (1 + deep / 2) : 0;
                if (numbered)
                    shown_put(l, line + deep, mark - 1, 0);
                else
                    shown_put(l, "•", 3, 0);
                int markw = sx_text_measure(a, a->font, l->shown + RUNS[0].s, RUNS[0].n);
                int hang = base + (markw + em > em * 2 ? markw + em : em * 2);
                NO_MERGE = 1;
                inline_md(l, line + deep + mark, n - deep - mark, 0);
                wrap_runs(a, f, l, 0, MD_TEXT, 0, base, hang, room);
            } else {
                inline_md(l, line, n, 0);
                wrap_runs(a, f, l, -1, MD_TEXT, 0, 0, 0, room);
            }
        }
        if (!nl)
            break;
        s = e + 1;
    }
    /* heights and the widest line */
    int y = 0, lh = sx_font_height(a->font);
    l->w = 0;
    for (int i = 0; i < l->nln; i++) {
        MdLine *ln = &l->ln[i];
        ln->top = y;
        if (ln->h == -1) {          /* an empty line */
            ln->h = lh / 2;
        } else if (ln->kind == MD_RULE) {
            ln->h = lh;
            if (l->w < room / 2)
                l->w = room / 2;
        } else {
            int asc = 0, desc = 0;
            XftFont *base = ln->kind == MD_CODE ? (f->code ? f->code : a->font) : a->font;
            asc = base->ascent;
            desc = base->descent;
            ln->h = 0;
            for (int k = 0; k < l->npc; k++) {
                if (l->pc[k].line != i)
                    continue;
                XftFont *ft = font_of(a, f, l->pc[k].style);
                if (ft->ascent > asc)
                    asc = ft->ascent;
                if (ft->descent > desc)
                    desc = ft->descent;
                int right = l->pc[k].x + sx_text_measure(a, ft, l->shown + l->pc[k].s, l->pc[k].n);
                if (right > l->w)
                    l->w = right;
            }
            ln->ascent = asc;
            ln->h = asc + desc + (ln->kind == MD_CODE ? sx_px(a, 2) : 0);
            if (ln->h < lh && ln->kind != MD_CODE)
                ln->h = lh;
        }
        y += ln->h;
    }
    l->h = y ? y : lh;
    if (l->w > room)
        l->w = room;
}

void md_paint(SxCanvas *cv, SxApp *a, MdFonts *f, const MdLayout *l, int x, int y, int room, const XftColor *fg)
{
    SxTheme *t = &a->theme;
    XftColor soft;
    sx_color_mix(a, &t->surface, &t->fg, 10, &soft);
    for (int i = 0; i < l->nln; i++) {
        const MdLine *ln = &l->ln[i];
        if (ln->kind == MD_CODE)
            sx_fill(cv, &soft, x - sx_px(a, 4), y + ln->top, room + sx_px(a, 8), ln->h);
        else if (ln->kind == MD_RULE)
            sx_fill(cv, &t->border, x, y + ln->top + ln->h / 2, l->w, sx_px(a, 1) > 0 ? sx_px(a, 1) : 1);
        else if (ln->kind == MD_QUOTE)
            sx_fill(cv, &t->border, x, y + ln->top, sx_px(a, 3), ln->h);
    }
    for (int k = 0; k < l->npc; k++) {
        const MdPiece *pc = &l->pc[k];
        const MdLine *ln = &l->ln[pc->line];
        XftFont *ft = font_of(a, f, pc->style);
        int px = x + pc->x, py = y + ln->top + (ln->ascent - ft->ascent);
        int pw = sx_text_measure(a, ft, l->shown + pc->s, pc->n);
        if ((pc->style & ST_CODE) && ln->kind != MD_CODE)
            sx_rrect(cv, &soft, px - sx_px(a, 2), y + ln->top, pw + sx_px(a, 4), ln->h, sx_px(a, 4));
        const XftColor *col = pc->style & ST_LINK ? &t->accent : pc->style & ST_DIM ? &t->dim : fg;
        sx_text_draw(cv, ft, col, px, py, l->shown + pc->s, pc->n);
        if (pc->style & ST_STRIKE)
            sx_fill(cv, col, px, py + ft->ascent * 2 / 3, pw, sx_px(a, 1) > 0 ? sx_px(a, 1) : 1);
    }
    XftColorFree(a->dpy, a->visual, a->cmap, &soft);
}

/* the words alone, as one line of speech: no marks, no code blocks, no addresses; a line that ends
 * without a stop gets one (the voice pauses there) */
char *md_plain(const char *text)
{
    MdLayout l = { 0 };
    size_t cap = strlen(text) + 16, o = 0;
    char *out = malloc(cap);
    if (!out)
        return NULL;
    int len = (int) strlen(text), s = 0, in_code = 0;
    while (s <= len) {
        const char *nl = memchr(text + s, '\n', (size_t) (len - s));
        int e = nl ? (int) (nl - text) : len, n = e - s;
        const char *line = text + s;
        int ind = 0;
        while (ind < n && line[ind] == ' ')
            ind++;
        NRUNS = 0;
        l.shown_len = 0;
        if (n - ind >= 3 && !strncmp(line + ind, "```", 3))
            in_code = !in_code;
        else if (!in_code && n > ind && !is_rule(line, n)) {
            int k = ind, mark, numbered;
            if (line[k] == '#') {
                while (k < n && line[k] == '#')
                    k++;
            } else if (line[k] == '>') {
                k++;
            } else if (starts_list(line + k, n - k, &mark, &numbered)) {
                k += mark;
            }
            while (k < n && line[k] == ' ')
                k++;
            inline_md(&l, line + k, n - k, 0);
            int kept = 0;           /* struck words were taken back: not said */
            for (int r = 0; r < NRUNS; r++)
                if (!(RUNS[r].st & ST_STRIKE)) {
                    memmove(l.shown + kept, l.shown + RUNS[r].s, (size_t) RUNS[r].n);
                    kept += RUNS[r].n;
                }
            l.shown_len = kept;
        }
        if (l.shown_len) {
            for (int i = 0; i < l.shown_len;) {     /* the words, without addresses */
                int we = i;
                while (we < l.shown_len && l.shown[we] != ' ')
                    we++;
                int url = !strncmp(l.shown + i, "http://", 7) || !strncmp(l.shown + i, "https://", 8);
                if (!url && we > i) {
                    if (o + (size_t) (we - i) + 4 > cap) {
                        char *t = realloc(out, cap = cap * 2 + (size_t) (we - i));
                        if (!t)
                            break;
                        out = t;
                    }
                    if (o && out[o - 1] != ' ')
                        out[o++] = ' ';
                    memcpy(out + o, l.shown + i, (size_t) (we - i));
                    o += (size_t) (we - i);
                }
                i = we;
                while (i < l.shown_len && l.shown[i] == ' ')
                    i++;
            }
            if (o && !strchr(".!?:;\"')", out[o - 1]) && !((unsigned char) out[o - 1] & 0x80))
                out[o++] = '.';
        }
        if (!nl)
            break;
        s = e + 1;
    }
    out[o] = 0;
    md_free(&l);
    return out;
}

void md_free(MdLayout *l)
{
    free(l->shown);
    free(l->pc);
    free(l->ln);
    memset(l, 0, sizeof *l);
}
