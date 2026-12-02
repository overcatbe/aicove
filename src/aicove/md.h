/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Markdown in an answer's bubble: laid out for a width, then drawn (md.c) */
#ifndef AICOVESX_MD_H
#define AICOVESX_MD_H
#include "slynx.h"

typedef struct {
    int s, n;                       /* in shown */
    int x, line;
    unsigned char style;
} MdPiece;

typedef struct {
    int top, h, ascent;
    unsigned char kind;             /* MD_TEXT, MD_CODE (a code block's line), MD_RULE, MD_QUOTE */
    int indent;
} MdLine;

typedef struct {
    char *shown;                    /* the text without its marks */
    int shown_len, shown_cap;
    MdPiece *pc;
    int npc, pccap;
    MdLine *ln;
    int nln, lncap;
    int w, h;                       /* the widest line, all of it */
} MdLayout;

/* the fonts it draws with (opened when first needed, again when the theme changes) */
typedef struct {
    XftFont *italic, *bold_italic, *code;
    unsigned serial;
} MdFonts;

void md_layout(SxApp *a, MdFonts *f, const char *text, int len, int room, MdLayout *out);
void md_paint(SxCanvas *cv, SxApp *a, MdFonts *f, const MdLayout *l, int x, int y, int room, const XftColor *fg);
void md_free(MdLayout *l);
char *md_plain(const char *text);     /* for speech: the words alone, one line (malloc'd) */
void md_fonts_free(SxApp *a, MdFonts *f);

#endif
