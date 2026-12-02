/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A picture's own window, from the icon at its corner in the chat: how it was made, from
 * pictures/<name>.txt beside it (the description the model wrote, the shape, the seed, the LoRA),
 * all of it to change. Again makes it anew with what's in the window and closes it; the new picture
 * comes into the chat under the old one (both stay). An empty seed: a new one each time. */
#define _GNU_SOURCE
#include "picwin.h"
#include "aitools.h"
#include "persona.h"
#include "../settings/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_LORAS 64
static const char *const SHAPE_IDS[] = { "wide", "square", "portrait", "landscape" };

typedef struct Win Win;
struct Win {
    Win *next;
    SysDialog *d;
    char dir[1024], picture[200];
    SxWidget *desc, *shape, *seed, *lora, *trigger, *again, *facefix;
    char lora_files[MAX_LORAS + 2][200];
    int n_loras;
    int busy;
    void (*made)(const char *dir, const char *picture, const char *why, void *data);
    void (*busy_cb)(int on);
    void *data;
};

static Win *WINS;
/* the seed as you last typed it (Again), kept for the next window: "2" stays 2, empty stays empty
 * (a new one each time), until you change it */
static char LAST_SEED[32];
static int HAVE_LAST_SEED;


/* one picture on its way: what's needed when it's done (the window is closed by then) */
typedef struct {
    char dir[1024];
    void (*made)(const char *dir, const char *picture, const char *why, void *data);
    void (*busy)(int on);
    void *data;
} Job;

static void painted(char *result, const char *note, const char *picture, void *data)
{
    (void) note;
    Job *j = data;
    if (j->busy)
        j->busy(0);
    if (j->made)                    /* the picture, or (NULL) why there's none */
        j->made(j->dir, picture, picture ? NULL : result, j->data);
    free(result);
    free(j);
}

static void again_clicked(SxWidget *wd, void *data)
{
    (void) wd;
    Win *w = sys_dialog_data(data);
    if (w->busy)
        return;
    char desc[4000];
    snprintf(desc, sizeof desc, "%s", sx_textbox_get(w->desc));
    sx_trim(desc);
    if (!*desc) {
        sys_dialog_status(w->d, _("It needs a description."));
        return;
    }
    int k = sx_dropdown_get(w->lora);
    char lora[420] = "";
    if (k > 0 && k <= w->n_loras) {
        char trig[200];
        snprintf(trig, sizeof trig, "%s", sx_entry_get(w->trigger));
        sx_trim(trig);
        snprintf(lora, sizeof lora, "%s%s%s", w->lora_files[k - 1], *trig ? " " : "", trig);
    }
    int sh = sx_dropdown_get(w->shape);
    long seed = atol(sx_entry_get(w->seed));
    snprintf(LAST_SEED, sizeof LAST_SEED, "%s", sx_entry_get(w->seed));
    HAVE_LAST_SEED = 1;
    Job *j = calloc(1, sizeof *j);
    if (!j)
        return;
    snprintf(j->dir, sizeof j->dir, "%s", w->dir);
    j->made = w->made;
    j->busy = w->busy_cb;
    j->data = w->data;
    if (j->busy)
        j->busy(1);
    aitools_picture(sys_app(), w->dir, desc, SHAPE_IDS[sh >= 0 && sh < 4 ? sh : 0], seed, lora,
                    sx_check_get(w->facefix), painted, j);
    sys_dialog_close(w->d);         /* the picture comes into the chat by itself */
}

static void gone(SysDialog *d, void *data)
{
    (void) d;
    Win *w = data;
    for (Win **at = &WINS; *at; at = &(*at)->next)
        if (*at == w) {
            *at = w->next;
            break;
        }
    free(w);
}

void picwin_open(const char *dir, const char *lora, const char *picture,
                 void (*made)(const char *dir, const char *picture, const char *why, void *data),
                 void (*busy)(int on), void *data)
{
    Win *w = calloc(1, sizeof *w);
    if (!w)
        return;
    snprintf(w->dir, sizeof w->dir, "%s", dir);
    snprintf(w->picture, sizeof w->picture, "%s", picture);
    w->made = made;
    w->busy_cb = busy;
    w->data = data;
    char desc[4000], shape[24], used[420];
    long seed;
    aitools_picture_info(dir, picture, desc, sizeof desc, shape, sizeof shape, &seed, used, sizeof used);
    w->d = sys_dialog_new(N_("Picture"), NULL, 640, 560, gone, w);
    if (!w->d) {
        free(w);
        return;
    }
    w->next = WINS;
    WINS = w;
    SysForm *f = sys_dialog_form(w->d);
    SxWindow *win = form_window(f);
    form_full_width(f);
    form_heading(f, N_("Prompt"));
    w->desc = sx_textbox_new(win, desc, 8);
    sx_textbox_wrap(w->desc, 1);
    form_tall(f, w->desc, 200);
    const char *shapes[4] = { _("Wide"), _("Square"), _("Portrait"), _("Landscape") };
    w->shape = sx_dropdown_new(win, shapes, 4, 0);     /* wide by default */
    form_row(f, _("Shape"), w->shape);
    char seedtext[32] = "";
    if (HAVE_LAST_SEED)             /* what you typed last time wins */
        snprintf(seedtext, sizeof seedtext, "%s", LAST_SEED);
    else if (seed > 0)
        snprintf(seedtext, sizeof seedtext, "%ld", seed);
    w->seed = sx_entry_new(win, seedtext, _("new"));
    sx_entry_digits(w->seed, 1);
    sx_entry_chars(w->seed, 12);
    form_row(f, _("Seed"), w->seed);
    /* the LoRA: the one it was made with, else none; the persona's own and the folder's to choose */
    char files[MAX_LORAS][200];
    int n = loras_list(files, MAX_LORAS);
    char ufile[300] = "", utrig[200] = "", pfile[300] = "", ptrig[200] = "";
    sscanf(used, "%299s %199s", ufile, utrig);
    sscanf(lora ? lora : "", "%299s %199s", pfile, ptrig);
    for (int i = 0; i < n; i++)
        snprintf(w->lora_files[w->n_loras++], 200, "%s", files[i]);
    const char *const extra[2] = { ufile, pfile };
    for (int k = 0; k < 2; k++) {   /* one that isn't in the folder (any more) still shows */
        int have = !*extra[k];
        for (int i = 0; i < w->n_loras && !have; i++)
            have = !strcmp(w->lora_files[i], extra[k]);
        if (!have && w->n_loras < MAX_LORAS + 2)
            snprintf(w->lora_files[w->n_loras++], 200, "%s", extra[k]);
    }
    const char *items[MAX_LORAS + 3];
    items[0] = _("None");
    int pick = 0;
    const char *want = *ufile ? ufile : pfile;     /* the picture's, else the persona's own (its face) */
    for (int i = 0; i < w->n_loras; i++) {
        items[i + 1] = w->lora_files[i];
        if (*want && !strcmp(w->lora_files[i], want))
            pick = i + 1;
    }
    w->lora = sx_dropdown_new(win, items, w->n_loras + 1, pick);
    w->trigger = sx_entry_new(win, *utrig ? utrig : ptrig, _("trigger word"));
    sx_entry_chars(w->trigger, 16);
    SxWidget *line[] = { w->lora, w->trigger };
    form_line(f, _("LoRA"), line, 2);
    w->facefix = sx_check_new(win, _("Face fix"), 1);
    form_wide(f, w->facefix);
    w->again = sys_dialog_button(w->d, N_("Again"), SX_BUTTON_ACCENT, again_clicked);
    sys_dialog_ready(w->d);
}
