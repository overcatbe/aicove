/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* AI → Pictures, Voice, Search: the servers the AIs use, one page each, built the same way:
 *
 *   your tools of that kind (~/.config/slynx/tools: pictures*, voice*, searxng*): running or
 *   not, Start / Stop (../tools.c: the same as the Tools page), Open
 *   what else runs on the ports such servers use (ComfyUI 8188, AUTOMATIC1111 / Forge 7860, Fooocus
 *   7865; SearXNG 8888; …), found in the kernel's socket tables (../ports.c), with Open
 *   Pictures also sets the LoRA folder (~/.config/slynx/ai "loras", ~/loras by default; the tools get
 *   it as $SLYNX_LORAS) and counts the faces in it
 *
 * Nothing at all: "such empty" and what the page is for. */
#define _GNU_SOURCE
#include "../sys.h"
#include "../ports.h"
#include "../tools.h"
#include "../remote.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXR 24
enum { G_NONE = 1, G_LIST, G_PICKED };

typedef struct {
    const char *prefixes[4];        /* tool ids starting with these */
    struct { int port; const char *name; } known[6];    /* other servers, by their usual port */
    int loras;                      /* count the LoRA folder */
    const char *empty;              /* what the page is for */
} Kind;

static const Kind PICTURES = {
    { "pictures", "image", "sd-", NULL },
    { { 8188, "ComfyUI" }, { 7860, N_("AUTOMATIC1111 / Forge, or sd-server") }, { 7865, "Fooocus" }, { 0, NULL } },
    1,
    N_("The image servers the AIs paint with: stable-diffusion.cpp's sd-server (as one of your tools), ComfyUI, "
       "AUTOMATIC1111 or Forge. Running ones are found by themselves; your tools are started and stopped here."),
};
static const Kind VOICE = {
    { "voice", "tts", "speech", NULL },
    { { 5002, "Coqui TTS" }, { 8880, "Kokoro" }, { 0, NULL } },
    0,
    N_("What reads answers aloud (text to speech): a voice server among your tools (VoxCPM2 …), or another one "
       "running here."),
};
static const Kind SEARCH = {
    { "searxng", "search", NULL, NULL },
    { { 8888, "SearXNG" }, { 0, NULL } },
    0,
    N_("The web search the AIs use: a SearXNG of your own, on this machine only. As one of your tools it is "
       "started and stopped here."),
};

static const Kind LISTEN = {
    { "whisper", "listen", "stt", NULL },
    { { 7880, "whisper-server" }, { 0, NULL } },
    0,
    N_("What turns your speech into text (speech to text): whisper.cpp's whisper-server as one of your tools. "
       "In the chat, hold the microphone beside Send and talk; the words land in the message field."),
};

typedef struct {
    int remote;                     /* index into R (another machine's), or -1 */
    int tool;                       /* index into T, or -1: something found on a port */
    int port;
    const char *name;
} Item;

static struct {
    SysForm *form;
    unsigned token;             /* form_token: still this page? (sys_form_is) */
    const Kind *k;
    Tool *t;
    int nt;
    Item it[MAXR];
    int n, picked;
    RemoteItem r[REMOTE_MAX];       /* the other machines' of this kind (Settings → Machines) */
    int nr;
    char text[MAXR][300];
    const char *rows[MAXR];
    int act[MAXR][2];           /* what each row's icons do (K_*) */
    SxWidget *head, *list, *title, *desc;
} P;

/* a row's icons: a tool's ▶ or ■ and ↗; another program's server only ↗ */
enum { K_START, K_STOP, K_OPEN };
static const char *const K_ICON[] = { "media-playback-start", "media-playback-stop", "go-jump" };
static const char *const K_TIP[] = { "Start", "Stop", "Open" };

static void row_icons(int row, const int *kinds, int n)
{
    const char *icons[2], *tips[2];
    for (int k = 0; k < n; k++) {
        P.act[row][k] = kinds[k];
        icons[k] = K_ICON[kinds[k]];
        tips[k] = K_TIP[kinds[k]];
    }
    sx_list_row_actions(P.list, row, icons, tips, n);
}

static int mine(const Tool *t)
{
    for (int i = 0; i < 4 && P.k->prefixes[i]; i++)
        if (!strncmp(t->id, P.k->prefixes[i], strlen(P.k->prefixes[i])))
            return 1;
    return 0;
}

static int lora_count(void)
{
    char full[1024];
    tools_loras_dir(full, sizeof full);
    DIR *d = opendir(full);
    if (!d)
        return -1;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        size_t l = strlen(e->d_name);
        n += l > 12 && !strcmp(e->d_name + l - 12, ".safetensors");
    }
    closedir(d);
    return n;
}

static void fill(void)
{
    if (!sys_form_is(P.form, P.token))
        return;
    P.n = 0;
    int running = 0;
    for (int i = 0; i < P.nt && P.n < MAXR; i++)
        if (mine(&P.t[i])) {
            Item *x = &P.it[P.n];
            x->remote = -1;
            x->tool = i;
            int st = tool_state(&P.t[i]);
            running += st == TOOL_RUNNING;
            snprintf(P.text[P.n], sizeof P.text[0], "%s %.100s\t%s\t%.60s\t%.120s", st == TOOL_RUNNING ? "●" : " ",
                     P.t[i].title, st == TOOL_RUNNING ? _("running") : st == TOOL_STARTING ? _("starting …") : _("stopped"),
                     P.t[i].address, P.t[i].desc);
            P.rows[P.n] = P.text[P.n];
            P.n++;
        }
    /* other servers on their usual ports, unless one of the tools runs there */
    static Port ports[512];
    int np = ports_read(ports, 512);
    for (int k = 0; k < 6 && P.k->known[k].port && P.n < MAXR; k++) {
        int port = P.k->known[k].port, listens = 0, ours = 0;
        for (int i = 0; i < np; i++)
            listens |= ports[i].tcp && ports[i].port == port;
        char want[16];
        snprintf(want, sizeof want, ":%d", port);
        for (int i = 0; i < P.n; i++)
            if (P.it[i].tool >= 0 && strstr(P.t[P.it[i].tool].address, want) &&
                tool_state(&P.t[P.it[i].tool]) == TOOL_RUNNING)
                ours = 1;
        if (!listens || ours || remote_tunnel(port, NULL, 0, NULL, 0))   /* a tunnel: listed as that machine's */
            continue;
        Item *x = &P.it[P.n];
        x->remote = -1;
        x->tool = -1;
        x->port = port;
        x->name = P.k->known[k].name;
        running++;
        /* TRANSLATORS: a list row; the tabs separate its columns, keep them */
        snprintf(P.text[P.n], sizeof P.text[0], _("● %s\trunning\thttp://127.0.0.1:%d\tstarted by another program"),
                 _(x->name), port);
        P.rows[P.n] = P.text[P.n];
        P.n++;
    }
    /* the other machines': started there, used here through a tunnel */
    static RemoteItem all[REMOTE_MAX];
    int na = remote_known(all, REMOTE_MAX);
    P.nr = 0;
    for (int i = 0; i < na && P.n < MAXR; i++) {
        int is = 0;
        for (int k = 0; k < 4 && P.k->prefixes[k] && !is; k++)
            is = !strncmp(all[i].id, P.k->prefixes[k], strlen(P.k->prefixes[k]));
        if (!is || all[i].kind == RK_MODEL || !all[i].present)
            continue;
        RemoteItem *r = &P.r[P.nr];
        *r = all[i];
        Item *x = &P.it[P.n];
        x->remote = P.nr++;
        x->tool = -1;
        x->port = remote_local_port(r);
        int runs = remote_runs(r), up = remote_available(r->host);
        running += runs;
        /* TRANSLATORS: a list row; the tabs separate its columns, keep them */
        snprintf(P.text[P.n], sizeof P.text[0], "%s %.100s\t%s\t🖥 %s\t%s", runs ? "●" : " ", r->name,
                 runs ? _("running there") : _("stopped"), r->host,
                 up ? _("on another machine, used here through ssh") : _("that machine doesn't answer"));
        P.rows[P.n] = P.text[P.n];
        P.n++;
    }
    form_show_group(P.form, G_NONE, P.n == 0);
    form_show_group(P.form, G_LIST, P.n > 0);
    char h[200];
    int loras = P.k->loras ? lora_count() : -1;
    if (loras >= 0)
        snprintf(h, sizeof h, ngettext("%d running   ·   %d LoRA (faces) in the LoRA folder",
                                       "%d running   ·   %d LoRAs (faces) in the LoRA folder", (unsigned long) loras),
                 running, loras);
    else
        snprintf(h, sizeof h, _("%d running"), running);
    sx_label_set(P.head, h);
    sx_list_set_items(P.list, P.rows, P.n, P.picked < P.n ? P.picked : -1);
    for (int i = 0; i < P.n; i++) {
        Item *x = &P.it[i];
        if (x->remote >= 0) {
            RemoteItem *r = &P.r[x->remote];
            int k[1] = { remote_runs(r) ? K_STOP : K_START };
            if (remote_available(r->host))
                row_icons(i, k, 1);
        } else if (x->tool >= 0) {
            int st = tool_state(&P.t[x->tool]);
            int k[2] = { st == TOOL_RUNNING || st == TOOL_STARTING ? K_STOP : K_START, K_OPEN };
            row_icons(i, k, 2);
        } else {
            int k[1] = { K_OPEN };
            row_icons(i, k, 1);
        }
    }
    sx_window_relayout(form_window(P.form));
}

static void on_action(SxWidget *w, int row, int act, void *d)
{
    (void) w; (void) d;
    if (row < 0 || row >= P.n || act < 0 || act > 1)
        return;
    P.picked = row;
    Item *x = &P.it[row];
    int kind = P.act[row][act];
    char msg[400] = "";
    if (x->remote >= 0) {
        RemoteItem *r = &P.r[x->remote];
        if (kind == K_START) {
            sys_status(_("Starting it there …"));
            remote_start(r, msg, sizeof msg);
        } else if (kind == K_STOP) {
            remote_stop_port(remote_local_port(r), msg, sizeof msg);
        }
    } else if (x->tool >= 0) {
        Tool *t = &P.t[x->tool];
        if (kind == K_START)
            tool_start(P.t, P.nt, t, msg, sizeof msg);
        else if (kind == K_STOP)
            tool_stop(t, msg, sizeof msg);
        else if (!*t->address || tool_state(t) != TOOL_RUNNING)
            snprintf(msg, sizeof msg, _("%s isn't running: start it first."), t->title);
        else
            tool_open(t);
    } else if (kind == K_OPEN) {
        char url[64];
        snprintf(url, sizeof url, "http://127.0.0.1:%d/", x->port);
        char *argv[] = { "xdg-open", url, NULL };
        sys_spawn(argv);
    }
    if (*msg)
        sys_status(msg);
    fill();
}

static void on_pick(SxWidget *w, void *d)
{
    (void) d;
    P.picked = sx_list_get(w);
    fill();
}

static void tick(SysForm *f)
{
    fill();
    form_after(f, 3000, tick);
}

static void load(SysForm *f)
{
    fill();
    form_after(f, 3000, tick);
}

static void build_kind(SysForm *f, const Kind *k)
{
    SxWindow *win = form_window(f);
    free(P.t);
    memset(&P, 0, sizeof P);
    P.form = f;
    P.token = form_token(f);
    P.k = k;
    P.picked = -1;
    P.t = calloc(TOOL_MAX, sizeof *P.t);
    P.nt = tools_load(P.t, TOOL_MAX);
    form_full_width(f);
    machines_line(f);
    form_group(f, G_NONE);
    form_heading(f, N_("such empty"));
    form_text(f, k->empty);
    form_group(f, G_LIST);
    P.head = sx_label_new(win, "", SX_LABEL_HEADING);
    form_wide(f, P.head);
    P.list = sx_list_new(win, NULL, 0, -1);
    sx_widget_on_change(P.list, on_pick, NULL);
    sx_list_on_action(P.list, on_action, NULL);
    form_fill(f, P.list, 160, 20);      /* what each one is: its last column */
    form_group(f, 0);
}

static void build_pictures(SysForm *f)
{
    build_kind(f, &PICTURES);
    form_gap(f);
    form_setting_path(f, N_("LoRA folder"), "ai", "loras",
                      N_("~/loras: the faces (.safetensors); tools get it as $SLYNX_LORAS"), "~/loras", 0);
}

static void load_pictures(SysForm *f)
{
    form_theme_load(f);             /* the LoRA folder field */
    load(f);
}

static void build_voice(SysForm *f)
{
    build_kind(f, &VOICE);
}

static void build_search(SysForm *f)
{
    build_kind(f, &SEARCH);
}

static void build_listen(SysForm *f)
{
    build_kind(f, &LISTEN);
}

const SysPage page_pictures = {
    .area = N_("AI"), .name = N_("Pictures"), .id = "ai/pictures",
    .words = "pictures images stable diffusion sd-server comfyui automatic1111 forge lora image server",
    .about = "The image servers the AIs paint with.",
    .build = build_pictures, .load = load_pictures, .apply = form_theme_apply,
};
const SysPage page_voice = {
    .area = N_("AI"), .name = N_("Voice"), .id = "ai/voice",
    .words = "voice tts speech text to speech voxcpm piper read aloud",
    .about = "What reads answers aloud.",
    .build = build_voice, .load = load,
};
const SysPage page_search = {
    .area = N_("AI"), .name = N_("Search"), .id = "ai/search",
    .words = "search web searxng search engine",
    .about = "The web search the AIs use.",

    .build = build_search, .load = load,
};
const SysPage page_listen = {
    .area = N_("AI"), .name = N_("Listen"), .id = "ai/listen",
    .words = "listen stt speech to text whisper dictation microphone talk",
    .about = "What turns your speech into text.",
    .build = build_listen, .load = load,
};
