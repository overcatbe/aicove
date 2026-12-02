/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A colour field: a field for "#rrggbb" and a box that shows the colour (a name X knows, like
 * "steelblue", is shown as its #rrggbb). A colour is taken once it
 * is a whole one (seven characters, # and six hex digits): "#d4f" on the way doesn't count. */
#include "slynx.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

struct SxColorField {
    SxApp *app;
    SxWidget *line[2];              /* the field, the box */
    char value[8];
    void (*changed)(SxColorField *cf, void *data);
    void *data;
};

static int whole(const char *s)
{
    if (strlen(s) != 7 || s[0] != '#')
        return 0;
    for (int i = 1; i < 7; i++)
        if (!isxdigit((unsigned char) s[i]))
            return 0;
    return 1;
}

static void typed(SxWidget *w, void *data)
{
    SxColorField *cf = data;
    const char *t = sx_entry_get(w);
    if (!whole(t) || !strcasecmp(t, cf->value))
        return;
    snprintf(cf->value, sizeof cf->value, "%s", t);
    for (char *p = cf->value; *p; p++)
        *p = (char) tolower((unsigned char) *p);
    sx_swatch_set(cf->line[1], cf->value);
    if (cf->changed)
        cf->changed(cf, cf->data);
}

/* the box was clicked: the colour chooser, right under it; every pick goes into the field */
static void picked(const char *hex, void *data)
{
    SxColorField *cf = data;
    sx_entry_set(cf->line[0], hex);
    typed(cf->line[0], cf);
}

static void open_chooser(SxWidget *box, void *data)
{
    SxColorField *cf = data;
    SxApp *a = box->win->app;
    int rx, ry;
    Window child;
    XTranslateCoordinates(a->dpy, box->win->win, a->root, box->x, box->y + box->h + sx_px(a, 2), &rx, &ry, &child);
    sx_color_pick(a, rx, ry, cf->value, picked, cf);
}

SxColorField *sx_color_field_new(SxWindow *win, void (*changed)(SxColorField *cf, void *data), void *data)
{
    SxColorField *cf = calloc(1, sizeof *cf);
    cf->app = win->app;
    cf->changed = changed;
    cf->data = data;
    cf->line[0] = sx_entry_new(win, "", "#rrggbb");
    sx_entry_chars(cf->line[0], 8);
    sx_entry_live(cf->line[0], 1);
    sx_widget_on_change(cf->line[0], typed, cf);
    cf->line[1] = sx_swatch_new(win);
    sx_widget_on_change(cf->line[1], open_chooser, cf);
    return cf;
}

void sx_color_field_set(SxColorField *cf, const char *color)
{
    cf->value[0] = 0;
    XColor xc;
    if (color && whole(color))
        snprintf(cf->value, sizeof cf->value, "%s", color);
    else if (color && *color && XParseColor(cf->app->dpy, cf->app->cmap, color, &xc))
        snprintf(cf->value, sizeof cf->value, "#%02x%02x%02x", xc.red >> 8, xc.green >> 8, xc.blue >> 8);
    sx_entry_set(cf->line[0], cf->value);
    sx_swatch_set(cf->line[1], cf->value);
}

const char *sx_color_field_get(SxColorField *cf)
{
    return cf->value;
}

int sx_color_field_widgets(SxColorField *cf, SxWidget ***line)
{
    *line = cf->line;
    return 2;
}

void sx_color_field_free(SxColorField *cf)
{
    free(cf);
}
