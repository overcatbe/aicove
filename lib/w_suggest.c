/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Suggestions under a field: type a part of a word, the words that match show in a small list
 * right under the field, a click picks one. Words that start with what was typed come first, then
 * the ones that contain it. Typing a word out in full picks it too.
 *
 * One SxSuggest (the words and the list) can serve several fields: the list moves to the field
 * being typed in. The fields must be live entries (sx_entry_live); attaching makes them so. */
#include "slynx.h"
#include <fontconfig/fontconfig.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_HITS 8
#define MAX_FIELDS 16

struct SxSuggest {
    SxWidget *list;
    char **words;
    int n;
    struct {
        SxWidget *entry;
        SxSuggestPicked picked;
        void *data;
    } field[MAX_FIELDS];
    int n_fields;
    int active;                     /* the field the list is under, -1 none */
    const char *hits[MAX_HITS];
};

void sx_suggest_hide(SxSuggest *s)
{
    s->active = -1;
    sx_widget_show(s->list, 0);
}

static void typed(SxWidget *entry, void *data)
{
    SxSuggest *s = data;
    int f = -1;
    for (int i = 0; i < s->n_fields; i++)
        if (s->field[i].entry == entry)
            f = i;
    if (f < 0)
        return;
    const char *t = sx_entry_get(entry);
    size_t tl = strlen(t);
    if (!tl) {
        sx_suggest_hide(s);
        return;
    }
    int n = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < s->n && n < MAX_HITS; k++) {
            int prefix = !strncasecmp(s->words[k], t, tl);
            if (pass == 0 ? prefix : !prefix && sx_fold_contains(s->words[k], t))
                s->hits[n++] = s->words[k];
        }
    int exact = -1;
    for (int k = 0; k < n; k++)
        if (!strcasecmp(s->hits[k], t))
            exact = k;
    if (exact >= 0 && s->field[f].picked)
        s->field[f].picked(entry, s->hits[exact], s->field[f].data);
    if (!n || (n == 1 && exact == 0)) {
        sx_suggest_hide(s);
        return;
    }
    sx_list_set_items(s->list, s->hits, n, -1);
    sx_list_floating(s->list, entry);
    s->active = f;
    sx_widget_show(s->list, 1);
    sx_widget_raise(s->list);       /* over everything, whenever the fields were made */
}

static void clicked(SxWidget *list, void *data)
{
    SxSuggest *s = data;
    int k = sx_list_get(list), f = s->active;
    if (f < 0 || k < 0)
        return;
    char word[256];
    snprintf(word, sizeof word, "%s", s->hits[k]);
    sx_entry_set(s->field[f].entry, word);
    sx_suggest_hide(s);
    if (s->field[f].picked)
        s->field[f].picked(s->field[f].entry, word, s->field[f].data);
}

static int by_name(const void *a, const void *b)
{
    return strcasecmp(*(char *const *) a, *(char *const *) b);
}

SxSuggest *sx_suggest_new(SxWindow *win, const char *const *words, int n)
{
    SxSuggest *s = calloc(1, sizeof *s);
    s->words = calloc((size_t) n + 1, sizeof *s->words);
    for (int i = 0; i < n; i++)
        s->words[i] = strdup(words[i]);
    s->n = n;
    s->active = -1;
    s->list = sx_list_new(win, NULL, 0, -1);
    sx_list_floating(s->list, NULL);
    sx_widget_on_change(s->list, clicked, s);
    sx_widget_show(s->list, 0);
    return s;
}

/* the words; the list is a widget and goes with its window (or sx_widget_destroy) */
void sx_suggest_free(SxSuggest *s)
{
    if (!s)
        return;
    for (int i = 0; i < s->n; i++)
        free(s->words[i]);
    free(s->words);
    free(s);
}

void sx_suggest_attach(SxSuggest *s, SxWidget *entry, SxSuggestPicked picked, void *data)
{
    if (s->n_fields == MAX_FIELDS)
        return;
    s->field[s->n_fields].entry = entry;
    s->field[s->n_fields].picked = picked;
    s->field[s->n_fields].data = data;
    s->n_fields++;
    sx_entry_live(entry, 1);
    sx_widget_on_change(entry, typed, s);
}

/* every font family fontconfig knows: sorted, each once */
SxSuggest *sx_suggest_fonts(SxWindow *win)
{
    FcPattern *p = FcPatternCreate();
    FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, (char *) NULL);
    FcFontSet *fs = FcFontList(NULL, p, os);
    FcObjectSetDestroy(os);
    FcPatternDestroy(p);
    int n = 0;
    const char **names = calloc(fs ? (size_t) fs->nfont + 1 : 1, sizeof *names);
    for (int i = 0; fs && i < fs->nfont; i++) {
        FcChar8 *fam;
        if (FcPatternGetString(fs->fonts[i], FC_FAMILY, 0, &fam) == FcResultMatch)
            names[n++] = (const char *) fam;
    }
    qsort(names, (size_t) n, sizeof *names, by_name);
    int k = 0;
    for (int i = 0; i < n; i++)
        if (!k || strcasecmp(names[k - 1], names[i]))
            names[k++] = names[i];
    SxSuggest *s = sx_suggest_new(win, names, k);      /* copies them, before the font set goes */
    free(names);
    if (fs)
        FcFontSetDestroy(fs);
    return s;
}
