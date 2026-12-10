/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* AIcove's personas: ~/AIcove/personas/<id>/ (persona.c). Everything in it is plain text:
 *   persona.txt                 name:, models:, settings (temperature: 0.7 …), empty line, the prompt
 *   memory/about-me.txt …       what it remembers, one memory per line (four files, MEMORY_*)
 *   models/<model>.txt          settings for that one model only, the same lines as in persona.txt
 *   picture.png                 its face */
#ifndef AICOVESX_PERSONA_H
#define AICOVESX_PERSONA_H
#include "slynx.h"

#define PERSONA_SETTINGS 16

/* settings as written ("temperature" "0.3") */
typedef struct {
    char keys[PERSONA_SETTINGS][32], values[PERSONA_SETTINGS][64];
    int n;
} PersonaSettings;

typedef struct {
    char id[128];                   /* its folder's name */
    char dir[1024];                 /* its folder */
    char name[128];                 /* name: */
    char models[512];               /* models: as written ("defiant, fable9"), "" none */
    char lora[300];                 /* lora: its file and trigger word ("wizard.safetensors wizardwz"), "" none */
    char voice[96];                 /* voice: its voice profile (the voice server's, "Wizard1__en"), "" none */
    char files[8];                  /* files: read | write: what it may do with this machine's files ("" nothing) */
    char machines[512];             /* machines: the ones it may reach ("here, box, server": here = this one,
                                     * the rest Hosts in ~/.ssh/config), "" none */
    int machine_commands;           /* machine-commands: ask: commands there too, each after your yes;
                                     * not there: it only looks */
    char *prompt;                   /* everything after the first empty line (malloc'd, never NULL) */
    PersonaSettings set;            /* the settings for every model */
    char *other;                    /* head lines it doesn't know (files: …), kept for saving (never NULL) */
    char picture[1300];             /* picture.png (or .jpg …) when there is one, else "" */
} Persona;

/* the settings a persona can have, in the order they're shown and saved */
typedef struct {
    const char *key;
    int kind;                       /* 0 a whole number, 1 a number, 2 on/off */
    const char *label;              /* N_() */
    const char *hint;               /* N_(): what it does, in a few words */
    double min, max, step, rest;    /* step > 0: a slider from min to max, resting at rest while not set */
    const char *tip;                /* N_(): what it does, for newcomers (a tooltip) */
} PersonaKnob;
extern const PersonaKnob PERSONA_KNOBS[];
extern const int N_PERSONA_KNOBS;
int persona_knob(const char *key);              /* its index, -1 not one */

/* the four memory files (memory/<file>.txt) and their names in the window (N_()) */
enum { MEMORY_ABOUT_ME, MEMORY_STORY, MEMORY_WORLD, MEMORY_STYLE, N_MEMORY };
extern const char *const MEMORY_FILES[N_MEMORY];
extern const char *const MEMORY_NAMES[N_MEMORY];

void personas_dir(char *out, size_t n);         /* ~/AIcove/personas */
/* a text file written whole or not at all (a new file beside it, then renamed); 0 = done, else errno */
int text_write(const char *path, const char *text);
int personas_load(Persona **out);               /* in order.txt's order, the rest by name; how many (Buddy made when none) */
int personas_save_order(const char *const *ids, int n);    /* ~/AIcove/order.txt; 0 done */
int persona_load(const char *id, Persona *p);   /* one, read anew; 0: it isn't there */
void persona_free(Persona *p);                  /* what one holds (not p itself) */
void personas_free(Persona *p, int n);

/* writes persona.txt (through a new file, then renamed: never half written); 0 = done, else errno */
int persona_save(const Persona *p);
/* a new persona with this name: its folder (from the name, made unique), name: only; id into
 * id_out; 0 = done */
int persona_create(const char *name, char *id_out, size_t n);
/* a copy under a new name: persona.txt, picture, memory, per-model settings; not its chats */
int persona_duplicate(const Persona *p, const char *name, char *id_out, size_t n);
int persona_trash(const Persona *p);            /* the whole folder into the trash; 0 = done */
/* after a new name: its folder renamed to fit it (name, name-2 … never over another one's), id and
 * dir follow; a folder that fits already stays. 0 = done */
int persona_rename_folder(Persona *p);
/* a picture as its face: cut square from the middle, made small, saved as picture.png */
int persona_set_picture(Persona *p, const char *from);
int persona_drop_picture(Persona *p);           /* into the trash */

/* memory: the file's text (malloc'd, "" when there's none); written back (empty: the file goes) */
char *persona_memory_read(const Persona *p, int which);
int persona_memory_write(const Persona *p, int which, const char *text);

/* settings for one model (models/<model>.txt); written back (none set: the file goes) */
void persona_model_settings_read(const Persona *p, const char *model, PersonaSettings *s);
int persona_model_settings_write(const Persona *p, const char *model, const PersonaSettings *s);

const char *settings_get(const PersonaSettings *s, const char *key);   /* NULL: not set */
void settings_put(PersonaSettings *s, const char *key, const char *value);   /* "" or NULL: unset */

/* slynxsys's LoRA folder (AI → Pictures: ai loras, ~/loras): its .safetensors files, sorted; how many */
void loras_dir(char *out, size_t n);
int loras_list(char (*names)[200], int max);

/* slynxsys's models (~/.config/slynx/models/<model>.txt): their file names (without .txt) and the
 * name: they show, sorted by it; how many */
int slynx_models(char (*ids)[64], char (*names)[128], int max);
/* the model that runs (llama-server's id: its file) is this one of slynxsys's (by its model: line,
 * else by the name) */
int slynx_model_is(const char *model, const char *running);

/* everything that goes with a message: the persona's settings, then those for the model that runs
 * (running: llama-server's id, "" none) over them. Numbers as numbers, thinking: off as
 * chat_template_kwargs.enable_thinking = false */
void persona_settings_to(const Persona *p, const char *running, SxJson *req);
/* one of models: is the one that runs; 1 also when models: is empty */
int persona_likes_model(const Persona *p, const char *running);

#endif
