/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Text with every character: what the font lacks comes from a font that has it.
 *
 * A theme font (Terminus, say) doesn't have every symbol: a window title with ✳ or ⠋ in it, an
 * emoji in a notification. Drawn as they are, those become empty boxes. So sx_text and
 * sx_text_width go through the text in runs: characters the font has, drawn with it; one it
 * hasn't, drawn with the theme's fallback font (font-fallback: DejaVu Sans Mono, geometric, with
 * thousands of characters), the same size; only what that one lacks too is looked for in any font.
 * Which font draws which character is looked up once and remembered: after the first time it
 * costs a table lookup. The remembered choices go when the fonts change (sx_text_fonts_changed,
 * called when the theme's fonts are opened again). slynxterm does the same for its grid. */
#include "slynx.h"
#include <stdint.h>
#include <string.h>

#define MAX_FALLBACK 32
#define CACHE 2048                      /* a power of two */

static XftFont *FALLBACK[MAX_FALLBACK];
static int N_FALLBACK;
static Display *DPY;
static struct {
    XftFont *base;
    uint32_t ch;
    XftFont *font;                      /* who draws it: base, a fallback, or base anyway (none has it) */
} CACHED[CACHE];

void sx_text_fonts_changed(Display *dpy)
{
    for (int i = 0; i < N_FALLBACK; i++)
        XftFontClose(dpy, FALLBACK[i]);
    N_FALLBACK = 0;
    memset(CACHED, 0, sizeof CACHED);
}

/* a font that has ch, as big as base: the theme's fallback family first, then any; NULL if
 * none has it. A new pattern, not base's: a bitmap font's (Terminus) would keep the search to
 * bitmap fonts, and those rarely have a symbol */
static XftFont *open_with(XftFont *base, uint32_t ch, const char *family)
{
    double px = 0;
    if (base->pattern)
        FcPatternGetDouble(base->pattern, FC_PIXEL_SIZE, 0, &px);
    if (px <= 0)
        px = base->ascent + base->descent;
    FcPattern *p = family ? FcNameParse((const FcChar8 *) family) : FcPatternCreate();
    if (!p)
        return NULL;
    FcPatternDel(p, FC_SIZE);
    FcPatternDel(p, FC_PIXEL_SIZE);
    FcPatternAddDouble(p, FC_PIXEL_SIZE, px);
    FcCharSet *cs = FcCharSetCreate();
    FcCharSetAddChar(cs, ch);
    FcPatternAddCharSet(p, FC_CHARSET, cs);
    XftDefaultSubstitute(DPY, DefaultScreen(DPY), p);   /* antialiasing and the like, as Xft has them */
    FcConfigSubstitute(NULL, p, FcMatchPattern);
    FcDefaultSubstitute(p);
    FcResult r;
    FcPattern *m = FcFontMatch(NULL, p, &r);
    FcCharSetDestroy(cs);
    FcPatternDestroy(p);
    if (!m)
        return NULL;
    FcCharSet *has = NULL;                  /* the best may not have it either: then nobody has */
    if (FcPatternGetCharSet(m, FC_CHARSET, 0, &has) != FcResultMatch || !FcCharSetHasChar(has, ch)) {
        FcPatternDestroy(m);
        return NULL;
    }
    XftFont *f = XftFontOpenPattern(DPY, m);
    if (!f)
        FcPatternDestroy(m);
    return f;
}

static XftFont *find_fallback(XftFont *base, uint32_t ch)
{
    for (int i = 0; i < N_FALLBACK; i++)
        if (XftCharExists(DPY, FALLBACK[i], ch))
            return FALLBACK[i];
    if (N_FALLBACK == MAX_FALLBACK)
        return NULL;
    const char *fam = sx_theme_get("font-fallback");
    XftFont *f = open_with(base, ch, fam && *fam ? fam : "DejaVu Sans Mono");
    if (!f)
        f = open_with(base, ch, NULL);      /* the fallback lacks it too: any font that has it */
    if (f)
        FALLBACK[N_FALLBACK++] = f;
    return f;
}

static XftFont *font_for(XftFont *base, uint32_t ch)
{
    if (ch < 0x80)                          /* ASCII: every font has it; no table needed */
        return base;
    unsigned h = (unsigned) (((uintptr_t) base >> 4) ^ (ch * 2654435761u)) & (CACHE - 1);
    for (int k = 0; k < 8; k++, h = (h + 1) & (CACHE - 1)) {
        if (!CACHED[h].base)
            break;
        if (CACHED[h].base == base && CACHED[h].ch == ch)
            return CACHED[h].font;
    }
    XftFont *f = base;
    if (!XftCharExists(DPY, base, ch)) {
        XftFont *fb = find_fallback(base, ch);
        if (fb)
            f = fb;
    }
    if (!CACHED[h].base || CACHED[h].base != base || CACHED[h].ch != ch) {
        CACHED[h].base = base, CACHED[h].ch = ch, CACHED[h].font = f;   /* a full row: the newest stays */
    }
    return f;
}

/* the next run: how many bytes from s are drawn by the same font, and which */
static int run(XftFont *base, const char *s, int len, XftFont **font)
{
    int i = 0;
    *font = NULL;
    while (i < len) {
        FcChar32 ch;
        int n = FcUtf8ToUcs4((const FcChar8 *) s + i, &ch, len - i);
        if (n <= 0) {                       /* not UTF-8: a byte as it is, in the base font */
            if (!*font)
                *font = base;
            else if (*font != base)
                break;
            i++;
            continue;
        }
        XftFont *f = font_for(base, ch);
        if (!*font)
            *font = f;
        else if (f != *font)
            break;
        i += n;
    }
    return i;
}

void sx_text_draw(SxCanvas *c, XftFont *f, const XftColor *col, int x, int y, const char *s, int len)
{
    DPY = c->app->dpy;
    int baseline = y + f->ascent;           /* every run on the base font's line */
    while (len > 0) {
        XftFont *rf;
        int n = run(f, s, len, &rf);
        if (n <= 0)
            break;
        XftDrawStringUtf8(c->xft, col, rf, x, baseline, (const FcChar8 *) s, n);
        XGlyphInfo g;
        XftTextExtentsUtf8(DPY, rf, (const FcChar8 *) s, n, &g);
        x += g.xOff;
        s += n, len -= n;
    }
}

int sx_text_measure(SxApp *app, XftFont *f, const char *s, int len)
{
    DPY = app->dpy;
    int w = 0;
    while (len > 0) {
        XftFont *rf;
        int n = run(f, s, len, &rf);
        if (n <= 0)
            break;
        XGlyphInfo g;
        XftTextExtentsUtf8(DPY, rf, (const FcChar8 *) s, n, &g);
        w += g.xOff;
        s += n, len -= n;
    }
    return w;
}

/* ---- old X text (STRING is Latin-1) and ours ---- */
char *sx_utf8_to_latin1(const char *s)
{
    size_t n = strlen(s), o = 0;
    char *out = malloc(n + 1);
    if (!out)
        return NULL;
    for (const unsigned char *p = (const unsigned char *) s; *p;) {
        unsigned c = *p;
        int len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
        unsigned cp = len == 1 ? c : len == 2 ? c & 0x1F : len == 3 ? c & 0x0F : c & 0x07;
        int ok = 1;
        for (int k = 1; k < len; k++) {
            if ((p[k] & 0xC0) != 0x80) {
                ok = 0;
                break;
            }
            cp = (cp << 6) | (p[k] & 0x3F);
        }
        if (!ok)
            len = 1, cp = '?';
        out[o++] = cp < 0x100 ? (char) cp : '?';
        p += len;
    }
    out[o] = 0;
    return out;
}

char *sx_latin1_to_utf8(const char *s, size_t n)
{
    char *out = malloc(n * 2 + 1);
    if (!out)
        return NULL;
    size_t o = 0;
    for (size_t i = 0; i < n && s[i]; i++) {
        unsigned char c = (unsigned char) s[i];
        if (c < 0x80) {
            out[o++] = (char) c;
        } else {
            out[o++] = (char) (0xC0 | (c >> 6));
            out[o++] = (char) (0x80 | (c & 0x3F));
        }
    }
    out[o] = 0;
    return out;
}
