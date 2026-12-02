/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A font chooser: everything needed to pick one font, for any slynx program.
 *
 *   [ family, with suggestions ]  [ 11 ]  (•) pt  ( ) px  [ ] Bold
 *   The quick brown fox …                                   ← the sample, in that very font
 *
 * It reads and gives back a fontconfig name: "DejaVu Sans:size=11", "Terminus:pixelsize=16",
 * ":weight=bold" for bold. pt grows with the scale; px is exact pixels (crisp bitmap fonts).
 * The size is typed, and taken once it is a sensible number (6 … 72): typing "16" doesn't
 * show a 1 px font on the way. */
#define _GNU_SOURCE                     /* strcasestr */
#include "slynx.h"
#include <fontconfig/fontconfig.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MIN_SIZE 6
#define MAX_SIZE 72
/* TRANSLATORS: the font chooser's sample: a pangram of your language; keep the special letters and digits */
static const char *SAMPLE = N_("The quick brown fox jumps over the lazy dog · äöü ß € 0123456789");

struct SxFontChooser {
    char family[128];
    int size, px, bold;
    char spec[320];
    SxWidget *line[5];              /* family, size, pt, px, bold */
    SxWidget *family_w, *size_w, *pt_w, *px_w, *bold_w, *sample;
    void (*changed)(SxFontChooser *fc, void *data);
    void *data;
};

/* ---- the name ---- */
static void parse(SxFontChooser *fc, const char *spec)
{
    snprintf(fc->family, sizeof fc->family, "sans-serif");
    fc->size = 11, fc->px = 0, fc->bold = 0;
    FcPattern *p = spec ? FcNameParse((const FcChar8 *) spec) : NULL;
    if (!p)
        return;
    FcChar8 *s;
    double d;
    int wt;
    if (FcPatternGetString(p, FC_FAMILY, 0, &s) == FcResultMatch)
        snprintf(fc->family, sizeof fc->family, "%s", (const char *) s);
    if (FcPatternGetDouble(p, FC_PIXEL_SIZE, 0, &d) == FcResultMatch) {
        fc->px = 1;
        fc->size = (int) (d + 0.5);
    } else if (FcPatternGetDouble(p, FC_SIZE, 0, &d) == FcResultMatch) {
        fc->size = (int) (d + 0.5);
    }
    if (FcPatternGetInteger(p, FC_WEIGHT, 0, &wt) == FcResultMatch && wt >= FC_WEIGHT_BOLD)
        fc->bold = 1;
    if (FcPatternGetString(p, FC_STYLE, 0, &s) == FcResultMatch && strcasestr((const char *) s, "bold"))
        fc->bold = 1;
    FcPatternDestroy(p);
}

/* back into a name; characters that mean something in a fontconfig name get a backslash */
static void unparse(SxFontChooser *fc)
{
    char fam[260];
    size_t k = 0;
    for (const char *s = fc->family; *s && k + 2 < sizeof fam; s++) {
        if (strchr("\\-:,", *s))
            fam[k++] = '\\';
        fam[k++] = *s;
    }
    fam[k] = 0;
    snprintf(fc->spec, sizeof fc->spec, "%s:%s=%d%s", fam, fc->px ? "pixelsize" : "size", fc->size,
             fc->bold ? ":weight=bold" : "");
}

static void show_size(SxFontChooser *fc)
{
    char n[8];
    snprintf(n, sizeof n, "%d", fc->size);
    sx_entry_set(fc->size_w, n);
}

static void changed(SxFontChooser *fc)
{
    unparse(fc);
    sx_sample_set_font(fc->sample, fc->spec);
    if (fc->changed)
        fc->changed(fc, fc->data);
}

/* ---- the controls ---- */
static void on_family(SxWidget *entry, const char *word, void *data)
{
    (void) entry;
    SxFontChooser *fc = data;
    if (!strcmp(fc->family, word))
        return;
    snprintf(fc->family, sizeof fc->family, "%s", word);
    changed(fc);
}

static void on_size(SxWidget *w, void *data)
{
    SxFontChooser *fc = data;
    int v = atoi(sx_entry_get(w));
    if (v < MIN_SIZE || v > MAX_SIZE || v == fc->size)
        return;                     /* not a size yet (or the same): wait for more */
    fc->size = v;
    changed(fc);
}

/* points ↔ pixels: the same size on a 96 dpi screen (1 pt = 4/3 px) */
static void on_unit(SxWidget *w, void *data)
{
    SxFontChooser *fc = data;
    if (!sx_check_get(w))
        return;
    int px = w == fc->px_w;
    if (px == fc->px)
        return;
    fc->size = px ? (fc->size * 4 + 1) / 3 : (fc->size * 3 + 2) / 4;
    fc->px = px;
    show_size(fc);
    changed(fc);
}

static void on_bold(SxWidget *w, void *data)
{
    SxFontChooser *fc = data;
    fc->bold = sx_check_get(w);
    changed(fc);
}

/* ---- for programs ---- */
SxFontChooser *sx_font_chooser_new(SxWindow *win, SxSuggest *families,
                                   void (*cb)(SxFontChooser *fc, void *data), void *data)
{
    static int group = 1000;        /* each chooser's pt/px are a radio group of their own */
    SxFontChooser *fc = calloc(1, sizeof *fc);
    fc->changed = cb;
    fc->data = data;
    fc->family_w = sx_entry_new(win, "", _("type a part of the name"));
    fc->size_w = sx_entry_new(win, "", "");
    sx_entry_chars(fc->size_w, 3);
    sx_entry_spin(fc->size_w, MIN_SIZE, MAX_SIZE);
    sx_entry_live(fc->size_w, 1);
    fc->pt_w = sx_radio_new(win, "pt", group, 1);
    fc->px_w = sx_radio_new(win, "px", group, 0);
    group++;
    fc->bold_w = sx_check_new(win, _("Bold"), 0);
    fc->sample = sx_sample_new(win, _(SAMPLE));
    if (families)
        sx_suggest_attach(families, fc->family_w, on_family, fc);
    else
        sx_entry_live(fc->family_w, 0);
    sx_widget_on_change(fc->size_w, on_size, fc);
    sx_widget_on_change(fc->pt_w, on_unit, fc);
    sx_widget_on_change(fc->px_w, on_unit, fc);
    sx_widget_on_change(fc->bold_w, on_bold, fc);
    SxWidget *line[5] = { fc->family_w, fc->size_w, fc->pt_w, fc->px_w, fc->bold_w };
    memcpy(fc->line, line, sizeof line);
    sx_font_chooser_set(fc, "sans-serif:size=11");
    return fc;
}

void sx_font_chooser_set(SxFontChooser *fc, const char *spec)
{
    parse(fc, spec);
    unparse(fc);
    sx_entry_set(fc->family_w, fc->family);
    show_size(fc);
    sx_check_set(fc->pt_w, !fc->px);
    sx_check_set(fc->px_w, fc->px);
    sx_check_set(fc->bold_w, fc->bold);
    sx_sample_set_font(fc->sample, fc->spec);
}

/* its own data; the widgets go with their window */
void sx_font_chooser_free(SxFontChooser *fc)
{
    free(fc);
}

const char *sx_font_chooser_get(SxFontChooser *fc)
{
    return fc->spec;
}

int sx_font_chooser_widgets(SxFontChooser *fc, SxWidget ***line, SxWidget **sample)
{
    if (line)
        *line = fc->line;
    if (sample)
        *sample = fc->sample;
    return 5;
}

void sx_font_chooser_refresh(SxFontChooser *fc)
{
    sx_sample_set_font(fc->sample, fc->spec);
}
