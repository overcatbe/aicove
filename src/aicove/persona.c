/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* AIcove's personas: one folder each in ~/AIcove/personas/<id>/, everything plain text, so any
 * of it can be written by hand as well as in the persona window:
 *
 *   persona.txt
 *     name: Historian
 *     models: defiant, fable9          what it likes to run on (slynxsys's model files)
 *     temperature: 0.7                 settings: they go with every message and win over the model's
 *     thinking: off
 *     lora: wizard.safetensors wizardwz         its LoRA and trigger word: its face in pictures of it
 *     voice: Wizard1__en               its voice (a profile of the voice server): answers read aloud
 *     files: read                      this machine's files: read, or write (each change asks you first)
 *     machines: here, box, server     the machines it may reach: here = this one, the others Hosts in
 *                                      ~/.ssh/config; it looks there, nothing more
 *     machine-commands: ask            and runs commands there too, each one after your yes
 *                                      an empty line, then
 *     You are a historian …            the prompt, as long as it likes
 *
 *   memory/about-me.txt, story-so-far.txt, world.txt, style-and-rules.txt
 *                                      what it remembers, one memory per line
 *   models/<model>.txt                 settings for that one model, the same lines; they win over the
 *                                      ones in persona.txt while that model runs
 *   picture.png                        its face
 *
 * Lines it doesn't know are kept as they are when it saves. No persona at all: Buddy is
 * made: the personas slynx ships (<datadir>/slynx/aicove/personas: Buddy, Balthazar, Scotty) are copied
 * in, Buddy first in the bar (not installed: Buddy with a name only). */
#define _GNU_SOURCE
#include "persona.h"
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

const PersonaKnob PERSONA_KNOBS[] = {
    { "thinking", 2, N_("Thinking"), N_("off: answers at once"), 0, 0, 0, 0, N_("Lets a thinking model reason before it answers. Off: faster answers.") },
    { "max_tokens", 0, N_("Longest answer"), N_("in tokens"), 0, 0, 0, 0, N_("The answer stops after this many tokens (a token is about ¾ of a word). Empty: no limit.") },
    /* the sliders: from, to, one step, where it rests while not set (the usual default) */
    { "temperature", 1, N_("Temperature"), N_("higher: freer"), 0, 2, 0.05, 0.8, N_("How adventurous each word choice is. 0.3 careful, 0.7–0.9 normal, 1.0–1.2 lively, above 1.5 it rambles.") },
    { "min_p", 1, N_("Min-p"), N_("drops unlikely words"), 0, 1, 0.01, 0.05, N_("Drops words much less likely than the best one. 0.05 is a good start, and it goes well with a high temperature.") },
    { "top_p", 1, N_("Top-p"), N_("likeliest words up to this share"), 0, 1, 0.01, 0.95, N_("Keeps only the likeliest words that together make up this share. Usually 0.95; 1 means off. With Min-p set, leave it at 1.") },
    { "top_k", 0, N_("Top-k"), N_("only this many words"), 0, 200, 1, 40, N_("Keeps only this many of the likeliest words. Usually 40; 0 means off.") },
    { "repeat_penalty", 1, N_("Repeat penalty"), N_("above 1: repeats less"), 1, 2, 0.01, 1, N_("Makes words it already used less likely. 1.0 is off, 1.05–1.1 is mild, and higher makes the text odd.") },
    { "dry_multiplier", 1, N_("DRY"), N_("against repeated phrases"), 0, 2, 0.05, 0, N_("Stops repeated phrases and loops. 0 is off, 0.8 is usual.") },
    { "xtc_probability", 1, N_("XTC chance"), N_("skips likeliest words"), 0, 1, 0.01, 0, N_("How often it skips the most obvious word for a less common one. 0 is off; 0.5 for creative writing.") },
    { "xtc_threshold", 1, N_("XTC threshold"), N_("skippable above this"), 0, 0.5, 0.01, 0.1, N_("Which words count as obvious enough to skip. Usually 0.1; higher means fewer get skipped.") },
    { "seed", 0, N_("Seed"), N_("same number, same answer"), 0, 0, 0, 0, N_("The same number with the same chat gives the same answer. Empty: different each time.") },
};
const int N_PERSONA_KNOBS = (int) (sizeof PERSONA_KNOBS / sizeof PERSONA_KNOBS[0]);

const char *const MEMORY_FILES[N_MEMORY] = { "about-me", "story-so-far", "world", "style-and-rules" };
const char *const MEMORY_NAMES[N_MEMORY] = { N_("About me"), N_("Story so far"), N_("World"), N_("Style and rules") };

static const char *const PICTURE_EXT[] = { "png", "jpg", "jpeg", "webp" };
#define N_PICTURE_EXT ((int) (sizeof PICTURE_EXT / sizeof PICTURE_EXT[0]))
#define PICTURE_SIZE 512            /* the face is kept this big (it's shown much smaller) */

int persona_knob(const char *key)
{
    for (int i = 0; i < N_PERSONA_KNOBS; i++)
        if (!strcmp(PERSONA_KNOBS[i].key, key))
            return i;
    return -1;
}

void personas_dir(char *out, size_t n)
{
    const char *home = getenv("HOME");
    snprintf(out, n, "%s/AIcove/personas", home ? home : "");
}

static char *read_all(const char *path)
{
    FILE *f = fopen(path, "re");
    if (!f)
        return NULL;
    char *s = NULL;
    size_t n = 0;
    ssize_t got = getdelim(&s, &n, '\0', f);   /* the whole file (it has no zero bytes) */
    fclose(f);
    if (got < 0) {
        free(s);
        return strdup("");          /* an empty file */
    }
    return s;
}

/* a file written whole or not at all: into a new one beside it, then renamed over it */
int text_write(const char *path, const char *text)
{
    if (sx_mkdirs_for(path, 0755))
        return errno ? errno : EIO;
    char tmp[1300];
    snprintf(tmp, sizeof tmp, "%s.new-%d", path, (int) getpid());
    FILE *f = fopen(tmp, "we");
    if (!f)
        return errno;
    size_t n = strlen(text);
    int ok = fwrite(text, 1, n, f) == n;
    ok = (fflush(f) == 0) && ok;
    ok = (fsync(fileno(f)) == 0) && ok;
    int err = ok ? 0 : (errno ? errno : EIO);
    if (fclose(f) != 0 && !err)
        err = errno;
    if (!err && rename(tmp, path) != 0)
        err = errno;
    if (err)
        unlink(tmp);
    return err;
}

/* a growing text */
typedef struct {
    char *s;
    size_t len, cap;
} Buf;

static void put(Buf *b, const char *s)
{
    size_t n = strlen(s);
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        while (b->len + n + 1 > cap)
            cap *= 2;
        char *t = realloc(b->s, cap);
        if (!t)
            return;
        b->s = t;
        b->cap = cap;
    }
    memcpy(b->s + b->len, s, n + 1);
    b->len += n;
}

const char *settings_get(const PersonaSettings *s, const char *key)
{
    for (int i = 0; i < s->n; i++)
        if (!strcmp(s->keys[i], key))
            return s->values[i];
    return NULL;
}

void settings_put(PersonaSettings *s, const char *key, const char *value)
{
    for (int i = 0; i < s->n; i++)
        if (!strcmp(s->keys[i], key)) {
            if (value && *value) {
                snprintf(s->values[i], sizeof s->values[i], "%s", value);
            } else {                /* unset: the last one into its place */
                s->n--;
                if (i != s->n) {
                    memcpy(s->keys[i], s->keys[s->n], sizeof s->keys[i]);
                    memcpy(s->values[i], s->values[s->n], sizeof s->values[i]);
                }
            }
            return;
        }
    if (value && *value && s->n < PERSONA_SETTINGS) {
        snprintf(s->keys[s->n], sizeof s->keys[0], "%s", key);
        snprintf(s->values[s->n], sizeof s->values[0], "%s", value);
        s->n++;
    }
}

/* "key: value" lines up to the first empty line (or the end): the known settings into s, the rest
 * (whole lines) into other when given; name: and models: into p when given. Returns where the head
 * ended (after its empty line). */
static const char *read_head(const char *text, Persona *p, PersonaSettings *s, Buf *other)
{
    const char *at = text;
    while (*at) {
        const char *eol = strchr(at, '\n');
        size_t len = eol ? (size_t) (eol - at) : strlen(at);
        char raw[700], line[700];
        snprintf(raw, sizeof raw, "%.*s", (int) (len < sizeof raw ? len : sizeof raw - 1), at);
        at = eol ? eol + 1 : at + len;
        snprintf(line, sizeof line, "%s", raw);
        sx_trim(line);
        if (!*line)
            break;
        char *colon = strchr(line, ':');
        int used = 0;
        if (colon) {
            *colon = 0;
            char *key = sx_trim(line), *value = sx_trim(colon + 1);
            for (char *k = key; *k; k++)
                *k = (char) tolower((unsigned char) *k);
            if (p && !strcmp(key, "name")) {
                snprintf(p->name, sizeof p->name, "%s", value);
                used = 1;
            } else if (p && !strcmp(key, "models")) {
                snprintf(p->models, sizeof p->models, "%s", value);
                used = 1;
            } else if (p && !strcmp(key, "lora")) {
                snprintf(p->lora, sizeof p->lora, "%s", value);
                used = 1;
            } else if (p && !strcmp(key, "voice")) {
                snprintf(p->voice, sizeof p->voice, "%s", value);
                used = 1;
            } else if (p && !strcmp(key, "files")) {
                snprintf(p->files, sizeof p->files, "%s", !strcmp(value, "read") || !strcmp(value, "write") ? value : "");
                used = 1;
            } else if (p && !strcmp(key, "machines")) {
                snprintf(p->machines, sizeof p->machines, "%s", value);
                used = 1;
            } else if (p && !strcmp(key, "machine-commands")) {
                p->machine_commands = !strcmp(value, "ask");
                used = 1;

            } else if (persona_knob(key) >= 0) {
                settings_put(s, key, value);
                used = 1;
            }
        }
        if (!used && other) {
            sx_trim(raw);
            put(other, raw);
            put(other, "\n");
        }
    }
    return at;
}

static void find_picture(Persona *p)
{
    *p->picture = 0;
    for (int i = 0; i < N_PICTURE_EXT; i++) {
        char path[1100];
        snprintf(path, sizeof path, "%s/picture.%s", p->dir, PICTURE_EXT[i]);
        if (access(path, R_OK) == 0) {
            snprintf(p->picture, sizeof p->picture, "%s", path);
            return;
        }
    }
}

static int load_one(const char *dir, const char *id, Persona *p)
{
    char path[1200];
    snprintf(path, sizeof path, "%s/%s/persona.txt", dir, id);
    char *text = read_all(path);
    if (!text)
        return 0;
    memset(p, 0, sizeof *p);
    snprintf(p->id, sizeof p->id, "%s", id);
    snprintf(p->dir, sizeof p->dir, "%s/%s", dir, id);
    snprintf(p->name, sizeof p->name, "%s", id);
    Buf other = { 0 };
    const char *rest = read_head(text, p, &p->set, &other);
    p->other = other.s ? other.s : strdup("");
    p->prompt = strdup(rest);
    if (p->prompt)
        sx_trim(p->prompt);
    free(text);
    if (!p->prompt || !p->other) {
        persona_free(p);
        return 0;
    }
    find_picture(p);
    return 1;
}

int persona_load(const char *id, Persona *p)
{
    char dir[1024];
    personas_dir(dir, sizeof dir);
    return load_one(dir, id, p);
}

static int by_name(const void *a, const void *b)
{
    return strcasecmp(((const Persona *) a)->name, ((const Persona *) b)->name);
}

/* ~/AIcove/order.txt: the bar's order, one persona (its folder's name) a line; who isn't in it
 * comes after, by name */
static void order_path(char *out, size_t n)
{
    const char *home = getenv("HOME");
    snprintf(out, n, "%s/AIcove/order.txt", home ? home : "");
}

static void apply_order(Persona *v, int n)
{
    char path[1100];
    order_path(path, sizeof path);
    char *t = read_all(path);
    if (!t)
        return;
    int placed = 0;
    for (char *line = strtok(t, "\n"); line && placed < n; line = strtok(NULL, "\n")) {
        for (int j = placed; j < n; j++)
            if (!strcmp(v[j].id, line)) {
                Persona keep = v[j];        /* to the next place; the others keep their order */
                memmove(&v[placed + 1], &v[placed], sizeof *v * (size_t) (j - placed));
                v[placed++] = keep;
                break;
            }
    }
    free(t);
}

int personas_save_order(const char *const *ids, int n)
{
    char path[1100], tmp[1200];
    order_path(path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "we");
    if (!f)
        return -1;
    for (int i = 0; i < n; i++)
        fprintf(f, "%s\n", ids[i]);
    if (fclose(f) || rename(tmp, path)) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

static int copy_file(const char *from, const char *to);

/* the personas slynx ships: copied in as they are (never over one that is there) */
static void copy_shipped(const char *dir)
{
#ifdef SLYNX_DATADIR
    const char *from = SLYNX_DATADIR "/personas";
    DIR *d = opendir(from);
#ifdef AICOVE_SOURCE
    if (!d) {                           /* not installed (run from the build folder): the source's */
        from = AICOVE_SOURCE "/data/personas";
        d = opendir(from);
    }
#endif
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char src[1200], dst[1200];
        snprintf(src, sizeof src, "%s/%s", from, e->d_name);
        snprintf(dst, sizeof dst, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(src, &st) || !S_ISDIR(st.st_mode) || access(dst, F_OK) == 0 || sx_mkdirs(dst, 0755))
            continue;
        DIR *pd = opendir(src);
        struct dirent *f;
        while (pd && (f = readdir(pd))) {
            char a[2400], b[2400];
            snprintf(a, sizeof a, "%s/%s", src, f->d_name);
            snprintf(b, sizeof b, "%s/%s", dst, f->d_name);
            if (f->d_name[0] != '.' && stat(a, &st) == 0 && S_ISREG(st.st_mode))
                copy_file(a, b);
        }
        if (pd)
            closedir(pd);
    }
    if (d)
        closedir(d);
#else
    (void) dir;
#endif
}

/* the folder empty or not there: the shipped ones; Buddy with a name only when he isn't among them */
static void make_buddy(const char *dir)
{
    copy_shipped(dir);
    char path[1200];
    snprintf(path, sizeof path, "%s/buddy/persona.txt", dir);
    if (sx_mkdirs_for(path, 0755))
        return;
    FILE *f = fopen(path, "wx");     /* never over one that is there */
    if (f) {
        fputs("name: Buddy\n\n", f);
        fclose(f);
    }
    char order[1100];                   /* Buddy first: he greets you */
    order_path(order, sizeof order);
    f = access(order, F_OK) == 0 ? NULL : fopen(order, "wx");
    if (f) {
        fputs("buddy\n", f);
        fclose(f);
    }
}

int personas_load(Persona **out)
{
    char dir[1024];
    personas_dir(dir, sizeof dir);
    *out = NULL;
    for (int round = 0; round < 2; round++) {
        DIR *d = opendir(dir);
        int n = 0, cap = 0;
        Persona *v = NULL;
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (e->d_name[0] == '.')
                continue;
            if (n == cap) {
                Persona *t = realloc(v, sizeof *v * (size_t) (cap = cap ? cap * 2 : 16));
                if (!t)
                    break;
                v = t;
            }
            if (load_one(dir, e->d_name, &v[n]))
                n++;
        }
        if (d)
            closedir(d);
        if (n || round) {
            if (n) {
                qsort(v, (size_t) n, sizeof *v, by_name);
                apply_order(v, n);
            }
            *out = v;
            return n;
        }
        free(v);
        make_buddy(dir);
    }
    return 0;
}

void persona_free(Persona *p)
{
    free(p->prompt);
    free(p->other);
    p->prompt = p->other = NULL;
}

void personas_free(Persona *p, int n)
{
    for (int i = 0; i < n; i++)
        persona_free(&p[i]);
    free(p);
}

/* settings lines in the knobs' order */
static void put_settings(Buf *b, const PersonaSettings *s)
{
    for (int k = 0; k < N_PERSONA_KNOBS; k++) {
        const char *v = settings_get(s, PERSONA_KNOBS[k].key);
        if (v && *v) {
            put(b, PERSONA_KNOBS[k].key);
            put(b, ": ");
            put(b, v);
            put(b, "\n");
        }
    }
}

int persona_save(const Persona *p)
{
    Buf b = { 0 };
    put(&b, "name: ");
    put(&b, p->name);
    put(&b, "\n");
    if (*p->models) {
        put(&b, "models: ");
        put(&b, p->models);
        put(&b, "\n");
    }
    if (*p->lora) {
        put(&b, "lora: ");
        put(&b, p->lora);
        put(&b, "\n");
    }
    if (*p->voice) {
        put(&b, "voice: ");
        put(&b, p->voice);
        put(&b, "\n");
    }
    if (*p->files) {
        put(&b, "files: ");
        put(&b, p->files);
        put(&b, "\n");
    }
    if (*p->machines) {
        put(&b, "machines: ");
        put(&b, p->machines);
        put(&b, "\n");
    }
    if (p->machine_commands)
        put(&b, "machine-commands: ask\n");
    put_settings(&b, &p->set);
    put(&b, p->other ? p->other : "");
    put(&b, "\n");
    put(&b, p->prompt ? p->prompt : "");
    if (p->prompt && *p->prompt)
        put(&b, "\n");
    if (!b.s)
        return ENOMEM;
    char path[1200];
    snprintf(path, sizeof path, "%s/persona.txt", p->dir);
    int err = text_write(path, b.s);
    free(b.s);
    return err;
}

/* a folder name from a name: small letters, digits and -, made unique; made (empty) */
/* a folder name from a name: small letters, digits and -, letters like ä as they are */
static void slug(const char *name, char *base, size_t bn)
{
    size_t k = 0;
    int dash = 0;
    for (const unsigned char *s = (const unsigned char *) name; *s && k < bn - 1; s++) {
        if (*s >= 0x80 && k + 4 >= bn - 1)      /* a letter like ä: never cut in half */
            break;
        if (isalnum(*s) || *s >= 0x80) {       /* ä, ö, λ … stay as they are (UTF-8) */
            if (dash && k)
                base[k++] = '-';
            if (k < bn - 1)
                base[k++] = (char) tolower(*s);
            dash = 0;
        } else {
            dash = 1;
        }
    }
    base[k] = 0;
    if (!*base)
        snprintf(base, bn, "persona");
}

/* the folder for a name, made unique (name, name-2 …) and made (empty) */
static int new_folder(const char *name, char *id, size_t n, char *dir_out, size_t dn)
{
    char base[100];
    slug(name, base, sizeof base);
    char dir[1024];
    personas_dir(dir, sizeof dir);
    char probe[1100];
    snprintf(probe, sizeof probe, "%s/x", dir);
    if (sx_mkdirs_for(probe, 0755))
        return errno ? errno : EIO;
    for (int i = 1; i < 1000; i++) {
        if (i == 1)
            snprintf(id, n, "%s", base);
        else
            snprintf(id, n, "%s-%d", base, i);
        snprintf(dir_out, dn, "%s/%s", dir, id);
        if (mkdir(dir_out, 0755) == 0)
            return 0;
        if (errno != EEXIST)
            return errno;
    }
    return EEXIST;
}

/* id is base, or base-2, base-3 … */
static int is_folder_for(const char *id, const char *base)
{
    size_t l = strlen(base);
    if (strncmp(id, base, l))
        return 0;
    if (!id[l])
        return 1;
    if (id[l] != '-' || !id[l + 1])
        return 0;
    for (const char *d = id + l + 1; *d; d++)
        if (!isdigit((unsigned char) *d))
            return 0;
    return 1;
}

int persona_rename_folder(Persona *p)
{
    char base[100];
    slug(p->name, base, sizeof base);
    if (is_folder_for(p->id, base))         /* it fits the name already (Buddy → BUDDY) */
        return 0;
    char dir[1024];
    personas_dir(dir, sizeof dir);
    for (int i = 1; i < 1000; i++) {
        char id[128], to[1200];
        if (i == 1)
            snprintf(id, sizeof id, "%s", base);
        else
            snprintf(id, sizeof id, "%s-%d", base, i);
        if ((size_t) snprintf(to, sizeof to, "%s/%s", dir, id) >= sizeof p->dir)
            return ENAMETOOLONG;
        /* never over another persona's folder */
        if (renameat2(AT_FDCWD, p->dir, AT_FDCWD, to, RENAME_NOREPLACE) == 0) {
            snprintf(p->id, sizeof p->id, "%s", id);
            memcpy(p->dir, to, strlen(to) + 1);     /* fits: checked above */
            find_picture(p);
            return 0;
        }
        if (errno != EEXIST)
            return errno;
    }
    return EEXIST;
}

int persona_create(const char *name, char *id_out, size_t n)
{
    Persona p;
    memset(&p, 0, sizeof p);
    int err = new_folder(name, p.id, sizeof p.id, p.dir, sizeof p.dir);
    if (err)
        return err;
    snprintf(p.name, sizeof p.name, "%s", name);
    p.prompt = (char *) "";
    p.other = (char *) "";
    err = persona_save(&p);
    if (!err)
        snprintf(id_out, n, "%s", p.id);
    return err;
}

static int copy_file(const char *from, const char *to)
{
    FILE *in = fopen(from, "re");
    if (!in)
        return errno;
    if (sx_mkdirs_for(to, 0755)) {
        fclose(in);
        return errno ? errno : EIO;
    }
    FILE *out = fopen(to, "wxe");
    if (!out) {
        int e = errno;
        fclose(in);
        return e;
    }
    char buf[65536];
    size_t got;
    int err = 0;
    while ((got = fread(buf, 1, sizeof buf, in)) > 0)
        if (fwrite(buf, 1, got, out) != got) {
            err = errno ? errno : EIO;
            break;
        }
    fclose(in);
    if (fclose(out) != 0 && !err)
        err = errno;
    return err;
}

/* every plain file of one subfolder (memory/, models/) over */
static void copy_folder_files(const char *from_dir, const char *to_dir, const char *sub)
{
    char from[1200], to[1200];
    snprintf(from, sizeof from, "%s/%s", from_dir, sub);
    DIR *d = opendir(from);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char a[1500], b[1500];
        snprintf(a, sizeof a, "%s/%s", from, e->d_name);
        snprintf(b, sizeof b, "%s/%s/%s", to_dir, sub, e->d_name);
        struct stat st;
        if (stat(a, &st) == 0 && S_ISREG(st.st_mode))
            copy_file(a, b);
    }
    if (d)
        closedir(d);
    (void) to;
}

int persona_duplicate(const Persona *p, const char *name, char *id_out, size_t n)
{
    Persona c = *p;
    int err = new_folder(name, c.id, sizeof c.id, c.dir, sizeof c.dir);
    if (err)
        return err;
    snprintf(c.name, sizeof c.name, "%s", name);
    err = persona_save(&c);         /* the same prompt, settings and other lines */
    if (err)
        return err;
    if (*p->picture) {
        const char *ext = strrchr(p->picture, '.');
        char to[1200];
        snprintf(to, sizeof to, "%s/picture%s", c.dir, ext ? ext : ".png");
        copy_file(p->picture, to);
    }
    copy_folder_files(p->dir, c.dir, "memory");
    copy_folder_files(p->dir, c.dir, "models");
    snprintf(id_out, n, "%s", c.id);
    return 0;
}

int persona_trash(const Persona *p)
{
    return sx_trash(p->dir);
}

int persona_set_picture(Persona *p, const char *from)
{
    int w, h;
    uint32_t *px = sx_pic_pixels(from, 2048, &w, &h);
    if (!px)
        return EINVAL;
    /* the middle square */
    int side = w < h ? w : h, x0 = (w - side) / 2, y0 = (h - side) / 2;
    uint32_t *sq = malloc((size_t) side * (size_t) side * 4);
    if (!sq) {
        free(px);
        return ENOMEM;
    }
    for (int y = 0; y < side; y++)
        memcpy(sq + (size_t) y * (size_t) side, px + (size_t) (y0 + y) * (size_t) w + x0, (size_t) side * 4);
    free(px);
    int sw = side, sh = side;
    sq = sx_pic_fit(sq, &sw, &sh, PICTURE_SIZE);
    char path[1200], tmp[1300];
    snprintf(path, sizeof path, "%s/picture.png", p->dir);
    snprintf(tmp, sizeof tmp, "%s/.picture-%d.png", p->dir, (int) getpid());
    int ok = sx_pic_save_png(tmp, sq, sw, sh, NULL, NULL, 0);
    free(sq);
    if (!ok || rename(tmp, path) != 0) {
        int e = errno ? errno : EIO;
        unlink(tmp);
        return e;
    }
    /* an older face in another format goes (into the trash: never lost) */
    for (int i = 1; i < N_PICTURE_EXT; i++) {
        char old[1200];
        snprintf(old, sizeof old, "%s/picture.%s", p->dir, PICTURE_EXT[i]);
        if (access(old, F_OK) == 0)
            sx_trash(old);
    }
    snprintf(p->picture, sizeof p->picture, "%s", path);
    return 0;
}

int persona_drop_picture(Persona *p)
{
    if (!*p->picture)
        return 0;
    int err = sx_trash(p->picture);
    if (!err)
        find_picture(p);
    return err;
}

static void memory_path(const Persona *p, int which, char *out, size_t n)
{
    snprintf(out, n, "%s/memory/%s.txt", p->dir, MEMORY_FILES[which]);
}

char *persona_memory_read(const Persona *p, int which)
{
    char path[1200];
    memory_path(p, which, path, sizeof path);
    char *s = read_all(path);
    return s ? s : strdup("");
}

int persona_memory_write(const Persona *p, int which, const char *text)
{
    char path[1200];
    memory_path(p, which, path, sizeof path);
    const char *t = text;
    while (*t && isspace((unsigned char) *t))
        t++;
    if (!*t)                        /* nothing to remember: no file */
        return unlink(path) == 0 || errno == ENOENT ? 0 : errno;
    size_t n = strlen(text);
    if (text[n - 1] == '\n')
        return text_write(path, text);
    char *with = malloc(n + 2);
    if (!with)
        return ENOMEM;
    snprintf(with, n + 2, "%s\n", text);
    int err = text_write(path, with);
    free(with);
    return err;
}

static void model_path(const Persona *p, const char *model, char *out, size_t n)
{
    snprintf(out, n, "%s/models/%s.txt", p->dir, model);
}

void persona_model_settings_read(const Persona *p, const char *model, PersonaSettings *s)
{
    memset(s, 0, sizeof *s);
    char path[1300];
    model_path(p, model, path, sizeof path);
    char *text = read_all(path);
    if (!text)
        return;
    read_head(text, NULL, s, NULL);
    free(text);
}

int persona_model_settings_write(const Persona *p, const char *model, const PersonaSettings *s)
{
    char path[1300];
    model_path(p, model, path, sizeof path);
    /* lines it doesn't know stay */
    Buf other = { 0 };
    char *old = read_all(path);
    if (old) {
        PersonaSettings ignore = { 0 };
        read_head(old, NULL, &ignore, &other);
        free(old);
    }
    Buf b = { 0 };
    put_settings(&b, s);
    if (other.s)
        put(&b, other.s);
    free(other.s);
    int err;
    if (!b.s || !*b.s)              /* nothing for this model: no file */
        err = unlink(path) == 0 || errno == ENOENT ? 0 : errno;
    else
        err = text_write(path, b.s);
    free(b.s);
    return err;
}

/* ---- slynxsys's LoRA folder ---- */
void loras_dir(char *out, size_t n)
{
    const char *v = sx_setting_get("ai", "loras"), *home = getenv("HOME");
    if (v && *v == '~')
        snprintf(out, n, "%s%s", home ? home : "", v + 1);
    else if (v && *v)
        snprintf(out, n, "%s", v);
    else
        snprintf(out, n, "%s/loras", home ? home : "");
}

static int by_str(const void *a, const void *b)
{
    return strcmp((const char *) a, (const char *) b);
}

int loras_list(char (*names)[200], int max)
{
    char dir[1024];
    loras_dir(dir, sizeof dir);
    DIR *d = opendir(dir);
    int n = 0;
    struct dirent *e;
    while (d && n < max && (e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (l > 12 && l < 200 && !strcmp(e->d_name + l - 12, ".safetensors"))
            memcpy(names[n++], e->d_name, l + 1);     /* fits: l < 200 */
    }
    if (d)
        closedir(d);
    qsort(names, (size_t) n, 200, by_str);
    return n;
}

/* ---- slynxsys's models ---- */
static void models_dir(char *out, size_t n)
{
    sx_config_path("slynx/models", out, n);   /* AIcove: ~/.config/aicove/models */
}

/* one line of a model file ("model", "name"), "" when it has none */
static void model_line(const char *model, const char *key, char *out, size_t n)
{
    *out = 0;
    char dir[1024], path[1200];
    models_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/%s.txt", dir, model);
    char *text = read_all(path);
    if (!text)
        return;
    size_t kl = strlen(key);
    for (char *save = NULL, *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *l = sx_trim(line);
        if (!strncasecmp(l, key, kl) && l[kl] == ':') {
            char *v = l + kl + 1;
            snprintf(out, n, "%s", sx_trim(v));
            break;
        }
    }
    free(text);
}

typedef struct {
    char id[64], name[128];
} ModelRow;

static int model_by_name(const void *a, const void *b)
{
    return strcasecmp(((const ModelRow *) a)->name, ((const ModelRow *) b)->name);
}

int slynx_models(char (*ids)[64], char (*names)[128], int max)
{
    char dir[1024];
    models_dir(dir, sizeof dir);
    DIR *d = opendir(dir);
    if (!d || max <= 0) {
        if (d)
            closedir(d);
        return 0;
    }
    ModelRow *rows = calloc((size_t) max, sizeof *rows);
    int n = 0;
    struct dirent *e;
    while (rows && n < max && (e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (e->d_name[0] == '.' || l < 5 || l - 4 >= sizeof rows[0].id || strcmp(e->d_name + l - 4, ".txt"))
            continue;
        snprintf(rows[n].id, sizeof rows[n].id, "%.*s", (int) (l - 4), e->d_name);
        model_line(rows[n].id, "name", rows[n].name, sizeof rows[n].name);
        if (!*rows[n].name)
            snprintf(rows[n].name, sizeof rows[n].name, "%s", rows[n].id);
        n++;
    }
    closedir(d);
    if (!rows)
        return 0;
    qsort(rows, (size_t) n, sizeof *rows, model_by_name);
    for (int i = 0; i < n; i++) {
        memcpy(ids[i], rows[i].id, sizeof ids[i]);
        memcpy(names[i], rows[i].name, sizeof names[i]);
    }
    free(rows);
    return n;
}

static const char *base_of(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

int slynx_model_is(const char *model, const char *running)
{
    if (!running || !*running || !model || !*model)
        return 0;
    char file[700];
    model_line(model, "model", file, sizeof file);
    if (*file && !strcasecmp(base_of(file), base_of(running)))
        return 1;
    return strcasestr(running, model) != NULL;
}

/* ---- what goes with a message ---- */
static void put_setting(SxJson *req, const char *key, const char *value)
{
    int k = persona_knob(key);
    if (k < 0 || !value || !*value)
        return;
    if (PERSONA_KNOBS[k].kind == 2) {
        int off = !strcasecmp(value, "off"), on = !strcasecmp(value, "on");
        if (off || on) {
            SxJson *kw = sx_json_new_object();
            sx_json_set(kw, "enable_thinking", sx_json_new_bool(on));
            sx_json_set(req, "chat_template_kwargs", kw);
        }
        return;
    }
    /* read as JSON: "0.3" is a number whatever the locale says; anything else is left out */
    SxJson *num = sx_json_parse(value, (size_t) -1, NULL);
    if (sx_json_is(num, SX_JSON_NUMBER)) {
        if (PERSONA_KNOBS[k].kind == 0) {
            long long v = sx_json_int(num, 0);
            sx_json_free(num);
            num = sx_json_new_int(v);
        }
        sx_json_set(req, key, num);
    } else {
        sx_json_free(num);
    }
}

/* the model of the persona's own models/ that runs now ("" none) */
static void model_running(const Persona *p, const char *running, char *out, size_t n)
{
    *out = 0;
    if (!running || !*running)
        return;
    char dir[1200];
    snprintf(dir, sizeof dir, "%s/models", p->dir);
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (e->d_name[0] == '.' || l < 5 || strcmp(e->d_name + l - 4, ".txt"))
            continue;
        char model[256];
        snprintf(model, sizeof model, "%.*s", (int) (l - 4), e->d_name);
        if (slynx_model_is(model, running)) {
            snprintf(out, n, "%s", model);
            break;
        }
    }
    if (d)
        closedir(d);
}

void persona_settings_to(const Persona *p, const char *running, SxJson *req)
{
    for (int i = 0; i < p->set.n; i++)
        put_setting(req, p->set.keys[i], p->set.values[i]);
    char model[256];
    model_running(p, running, model, sizeof model);
    if (*model) {
        PersonaSettings s;
        persona_model_settings_read(p, model, &s);
        for (int i = 0; i < s.n; i++)       /* over the persona's own */
            put_setting(req, s.keys[i], s.values[i]);
    }
}

int persona_likes_model(const Persona *p, const char *running)
{
    if (!*p->models)
        return 1;
    char list[512];
    snprintf(list, sizeof list, "%s", p->models);
    for (char *save = NULL, *one = strtok_r(list, ",", &save); one; one = strtok_r(NULL, ",", &save)) {
        sx_trim(one);
        if (*one && slynx_model_is(one, running))
            return 1;
    }
    return 0;
}
