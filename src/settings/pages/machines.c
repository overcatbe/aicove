/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Settings → Machines: the other computers whose models, image servers, voices and web search
 * AIcove can use (../remote.c).
 *
 *   every Host in ~/.ssh/config (and the machines named in ai "machines" that aren't there), one row
 *   each: in AIcove or not, and what it has, or why it didn't answer (ssh's own words, or "neither
 *   AIcove nor slynx is installed there", or what the machine itself says keeps its models from
 *   running: "its models folder … isn't there")
 *   + / − puts it into AIcove or takes it out (ai "machines"); ↻ asks it again
 *   the picked one, under the list: its address, its models and helpers, its problems
 *
 * A machine in AIcove is asked when the tab opens (ssh, in the background, 5 s at most). Its models
 * then show in Models, its helpers in Pictures, Voice and Search, marked with its name. The tab
 * saves by itself: no Apply. */
#define _GNU_SOURCE
#include "../sys.h"
#include "../remote.h"
#include <ctype.h>
#include <stdint.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAXM 64

enum { G_NONE = 1, G_LIST };
enum { A_USE, A_DROP, A_ASK };
static const char *const A_ICON[] = { "list-add", "network-disconnect", "view-refresh" };
static const char *const A_TIP[] = { N_("Use in AIcove"), N_("Don't use in AIcove"), N_("Ask it again") };

static struct {
    SysForm *form;
    unsigned token;
    SshHost h[MAXM];
    int n, picked;
    int used[MAXM], asking[MAXM];
    char text[MAXM][500];
    const char *rows[MAXM];
    int act[MAXM][2];
    SxWidget *head, *list, *details, *check, *add;
} P;

static int here(void)
{
    return sys_form_is(P.form, P.token);
}

/* ---- the machines: ~/.ssh/config's, and the ones named in the setting that it doesn't have ---- */
static void read_machines(void)
{
    P.n = remote_ssh_hosts(P.h, MAXM);
    char hosts[16][64];
    int nm = remote_machines(hosts, 16);
    for (int i = 0; i < nm && P.n < MAXM; i++) {
        int known = 0;
        for (int k = 0; k < P.n && !known; k++)
            known = !strcmp(P.h[k].name, hosts[i]);
        if (!known) {
            memset(&P.h[P.n], 0, sizeof P.h[0]);
            snprintf(P.h[P.n++].name, sizeof P.h[0].name, "%s", hosts[i]);
        }
    }
    for (int k = 0; k < P.n; k++) {
        P.used[k] = 0;
        for (int i = 0; i < nm; i++)
            P.used[k] |= !strcmp(P.h[k].name, hosts[i]);
    }
}

/* what a machine has, in a few words: "14 text models · pictures · voice · search" */
static void summary(const char *host, char *out, size_t n)
{
    static RemoteItem it[REMOTE_MAX];
    int ni = remote_known_host(host, it, REMOTE_MAX), models = 0, kinds[RK_KINDS] = { 0 };
    for (int i = 0; i < ni; i++)
        if (!strcmp(it[i].host, host) && it[i].present) {
            models += it[i].kind == RK_MODEL;
            kinds[it[i].kind] = 1;
        }
    *out = 0;
    if (models)
        snprintf(out, n, ngettext("%d text model", "%d text models", (unsigned long) models), models);
    static const char *const K[RK_KINDS] = { NULL, N_("pictures"), N_("voice"), N_("search"), N_("listen") };
    for (int k = 1; k < RK_KINDS; k++)
        if (kinds[k])
            snprintf(out + strlen(out), n - strlen(out), "%s%s", *out ? " · " : "", _(K[k]));
    if (!*out)
        snprintf(out, n, "%s", _("nothing set up there"));
}

static void fill(void)
{
    if (!here())
        return;
    int in = 0, ok = 0;
    for (int k = 0; k < P.n; k++) {
        const char *name = P.h[k].name;
        char state[400], has[200], why[300], prob[1][300];
        int answered = remote_available(name);
        if (P.asking[k]) {
            snprintf(state, sizeof state, "%s", _("asking …"));
        } else if (answered) {
            summary(name, has, sizeof has);
            int np = remote_problems(name, prob, 1);
            snprintf(state, sizeof state, "%s%s", has, np ? _(" · ⚠ see below") : "");
        } else if (remote_asked(name) && remote_why(name, why, sizeof why)) {
            snprintf(state, sizeof state, _("no answer: %s"), why);
        } else {
            snprintf(state, sizeof state, "%s", P.used[k] ? _("not asked yet") : "");
        }
        in += P.used[k];
        ok += P.used[k] && answered;
        snprintf(P.text[k], sizeof P.text[0], "%s%s\t%.120s\t%s\t%.300s", P.used[k] && answered ? "● " : "", name,
                 *P.h[k].address ? P.h[k].address : name, P.used[k] ? _("in AIcove") : _("not used"), state);
        P.rows[k] = P.text[k];
    }
    form_show_group(P.form, G_NONE, P.n == 0);
    form_show_group(P.form, G_LIST, P.n > 0);
    char h[200];
    snprintf(h, sizeof h, _("%d in AIcove · %d answered"), in, ok);
    sx_label_set(P.head, h);
    sx_list_set_items(P.list, P.rows, P.n, P.picked < P.n ? P.picked : -1);
    for (int k = 0; k < P.n; k++) {
        P.act[k][0] = P.used[k] ? A_DROP : A_USE;
        P.act[k][1] = A_ASK;
        const char *icons[2] = { A_ICON[P.act[k][0]], A_ICON[A_ASK] },
                   *tips[2] = { _(A_TIP[P.act[k][0]]), _(A_TIP[A_ASK]) };
        sx_list_row_actions(P.list, k, icons, tips, 2);
    }
    /* the picked one, in full */
    char d[3000] = "";
    if (P.picked >= 0 && P.picked < P.n) {
        const SshHost *x = &P.h[P.picked];
        size_t l = 0;
        l += (size_t) snprintf(d + l, sizeof d - l, "%s", x->name);
        if (*x->address || *x->user)
            l += (size_t) snprintf(d + l, sizeof d - l, "   (%s%s%s)", x->user, *x->user ? "@" : "",
                                   *x->address ? x->address : x->name);
        char why[300], prob[6][300];
        if (remote_available(x->name)) {
            static RemoteItem it[REMOTE_MAX];
            int ni = remote_known_host(x->name, it, REMOTE_MAX);
            static const char *const K[RK_KINDS] = { N_("Text models"), N_("Pictures"), N_("Voice"), N_("Search"),
                                                     N_("Listen") };
            for (int k = 0; k < RK_KINDS && l < sizeof d; k++) {
                int first = 1;
                for (int i = 0; i < ni && l < sizeof d; i++) {
                    if (strcmp(it[i].host, x->name) || it[i].kind != k)
                        continue;
                    l += (size_t) snprintf(d + l, sizeof d - l, "%s%s%s%s", first ? "\n" : ", ",
                                           first ? _(K[k]) : "", first ? ": " : "", it[i].name);
                    if (!it[i].present && l < sizeof d)
                        l += (size_t) snprintf(d + l, sizeof d - l, "%s", _(" (missing there)"));
                    first = 0;
                }
            }
            int np = remote_problems(x->name, prob, 6);
            for (int i = 0; i < np && l < sizeof d; i++)
                l += (size_t) snprintf(d + l, sizeof d - l, "\n⚠ %s", prob[i]);
            if (!P.used[P.picked] && l < sizeof d)
                snprintf(d + l, sizeof d - l, "\n%s", _("Not in AIcove: + puts it in."));
        } else if (remote_asked(x->name) && remote_why(x->name, why, sizeof why)) {
            snprintf(d + l, sizeof d - l, "\n%s %s", _("It didn't answer:"), why);
        } else if (!P.used[P.picked]) {
            snprintf(d + l, sizeof d - l, "\n%s", _("Not in AIcove: + puts it in and asks it what it has."));
        }
    }
    sx_para_set(P.details, d);
    sx_window_relayout(form_window(P.form));
}

/* ---- asking, in the background ---- */
static void answered(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    char *host = data;
    remote_store(host, code, out);
    if (here())
        for (int k = 0; k < P.n; k++)
            if (!strcmp(P.h[k].name, host))
                P.asking[k] = 0;
    free(host);
    fill();
}

static void ask(int k)
{
    if (P.asking[k])
        return;
    char *argv[8], buf[1024], *host = strdup(P.h[k].name);
    remote_ask_argv(P.h[k].name, argv, buf, sizeof buf);
    if (host && sx_run_async(sys_app(), argv, NULL, NULL, SX_RUN_STDERR, answered, host) >= 0)
        P.asking[k] = 1;
    else
        free(host);
}

static void on_action(SxWidget *w, int row, int act, void *data)
{
    (void) w; (void) data;
    if (row < 0 || row >= P.n || act < 0 || act > 1)
        return;
    P.picked = row;
    char msg[300] = "";
    switch (P.act[row][act]) {
    case A_USE:
        if (remote_use(sys_app(), P.h[row].name, 1)) {
            P.used[row] = 1;
            snprintf(msg, sizeof msg, _("%s is in AIcove now."), P.h[row].name);
            ask(row);
        } else {
            snprintf(msg, sizeof msg, "%s", _("The settings couldn't be saved."));
        }
        break;
    case A_DROP:
        if (remote_use(sys_app(), P.h[row].name, 0)) {
            P.used[row] = 0;
            snprintf(msg, sizeof msg, _("AIcove doesn't use %s any more."), P.h[row].name);
        }
        break;
    case A_ASK:
        ask(row);
        break;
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

static void on_check(SxWidget *w, void *d)
{
    (void) w; (void) d;
    for (int k = 0; k < P.n; k++)
        if (P.used[k])
            ask(k);
    fill();
}

/* ---- Add a machine: a new computer, connected step by step ----
 *   1 its name, address, user, port      → its key fetched (ssh-keyscan), its fingerprint shown
 *   2 "Yes, that's it"                    → into ~/.ssh/known_hosts; a key that works already
 *                                           (yours, the agent's) is used; else ~/.ssh/aicove_<name>
 *                                           is made and copied over: its password asked once, in
 *                                           AIcove's own window (aicove --askpass), never kept
 *   3 a Host block into ~/.ssh/config, ssh <name> tried without a password, the machine into
 *     AIcove and asked what it has */
enum { W_START, W_SCANNING, W_CONFIRM, W_WORKING };

static struct {
    SysDialog *d;
    unsigned gen;                   /* this dialog's: a late answer for a closed one is dropped */
    SxWidget *name, *address, *user, *port, *finger, *go;
    int step, port_n, key_works;
    char host[64], addr[128], usr[64], scan[8192], key[1024];
} W;

static int wiz_here(unsigned gen)
{
    return W.d && W.gen == gen;
}

static void wiz_say(const char *text)
{
    if (W.d)
        sys_dialog_status(W.d, text);
}

static void wiz_gone(SysDialog *d, void *data)
{
    (void) d; (void) data;
    memset(&W, 0, sizeof W);
}

static void home_file(const char *rel, char *out, size_t n)
{
    const char *h = getenv("HOME");
    snprintf(out, n, "%s/%s", h ? h : "", rel);
}

/* a plain word: letters, digits, . - _ (a name, a user, an address) */
static int plain(const char *s, const char *more)
{
    if (!*s)
        return 0;
    for (; *s; s++)
        if (!isalnum((unsigned char) *s) && !strchr(more, *s))
            return 0;
    return 1;
}

/* ssh's own argument for where it goes: user@address, its port apart */
static void target(char *out, size_t n)
{
    snprintf(out, n, "%s@%s", W.usr, W.addr);
}

static void wiz_last_line(const char *out, char *line, size_t n)
{
    *line = 0;
    for (const char *l = out ? out : ""; *l;) {
        const char *e = strchr(l, '\n');
        size_t len = e ? (size_t) (e - l) : strlen(l);
        if (len)
            snprintf(line, n, "%.*s", (int) (len < n - 1 ? len : n - 1), l);
        l = e ? e + 1 : l + len;
    }
}

/* 3: the Host block, then ssh <name> without a password */
static void wiz_tested(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    unsigned gen = (unsigned) (uintptr_t) data;
    if (!wiz_here(gen))
        return;
    if (code != 0) {
        char line[300], msg[400];
        wiz_last_line(out, line, sizeof line);
        snprintf(msg, sizeof msg, _("ssh %s still asks for a password: %s"), W.host, line);
        wiz_say(msg);
        W.step = W_CONFIRM;
        sx_widget_disable(W.go, 0);
        return;
    }
    char host[64], msg[300];
    snprintf(host, sizeof host, "%s", W.host);      /* the dialog's state goes with it */
    remote_use(sys_app(), host, 1);
    snprintf(msg, sizeof msg, _("%s is connected and in AIcove."), host);
    sys_status(msg);
    sys_dialog_close(W.d);
    if (here()) {
        read_machines();
        for (int k = 0; k < P.n; k++)
            if (!strcmp(P.h[k].name, host)) {
                P.picked = k;
                ask(k);
            }
        fill();
    }
}

static int write_host_block(char *msg, size_t n)
{
    char path[1024], dir[1024];
    home_file(".ssh", dir, sizeof dir);
    mkdir(dir, 0700);
    home_file(".ssh/config", path, sizeof path);
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    FILE *f = fd >= 0 ? fdopen(fd, "a") : NULL;
    if (!f) {
        snprintf(msg, n, _("~/.ssh/config can't be written."));
        if (fd >= 0)
            close(fd);
        return 0;
    }
    /* a line of its own: the file may not end with one */
    fprintf(f, "\n# %s (added by AIcove)\nHost %s\n    HostName %s\n    User %s\n", W.host, W.host, W.addr, W.usr);
    if (W.port_n != 22)
        fprintf(f, "    Port %d\n", W.port_n);
    if (!W.key_works) {
        char key[1100];
        snprintf(key, sizeof key, "~/.ssh/aicove_%s", W.host);
        fprintf(f, "    IdentityFile %s\n    IdentitiesOnly yes\n", key);
    }
    return fclose(f) == 0;
}

static void wiz_finish(void)
{
    char msg[300];
    if (!write_host_block(msg, sizeof msg)) {
        wiz_say(msg);
        return;
    }
    wiz_say(_("Trying ssh without a password …"));
    char *argv[] = { "ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=8", W.host, "true", NULL };
    if (sx_run_async(sys_app(), argv, NULL, NULL, SX_RUN_STDERR, wiz_tested, (void *) (uintptr_t) W.gen) < 0)
        wiz_say(_("ssh couldn't be started."));
}

/* 2b: the key copied over (the password asked in AIcove's window) */
static void wiz_copied(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    unsigned gen = (unsigned) (uintptr_t) data;
    if (!wiz_here(gen))
        return;
    if (code != 0) {
        char line[300], msg[400];
        wiz_last_line(out, line, sizeof line);
        snprintf(msg, sizeof msg, _("The key couldn't be put there: %s"), *line ? line : _("cancelled"));
        wiz_say(msg);
        W.step = W_CONFIRM;
        sx_widget_disable(W.go, 0);
        return;
    }
    wiz_finish();
}

static void wiz_copy_key(void)
{
    char key[1100], pub[1200], self[1024] = "aicove";
    snprintf(key, sizeof key, "%s/.ssh/aicove_%s", getenv("HOME") ? getenv("HOME") : "", W.host);
    snprintf(pub, sizeof pub, "%s.pub", key);
    if (access(key, F_OK) != 0) {
        char *gen[] = { "ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-C", "aicove", "-f", key, NULL };
        if (sx_run(gen, NULL, NULL, SX_RUN_QUIET, NULL) != 0) {
            wiz_say(_("ssh-keygen couldn't make a key."));
            return;
        }
    }
    FILE *f = fopen(pub, "re");
    if (!f || !fgets(W.key, sizeof W.key, f)) {
        if (f)
            fclose(f);
        wiz_say(_("The new key can't be read."));
        return;
    }
    fclose(f);
    ssize_t k = readlink("/proc/self/exe", self, sizeof self - 1);
    if (k > 0) {
        self[k] = 0;
        size_t len = strlen(self);              /* updated while running: the new one, same path */
        if (len > 10 && !strcmp(self + len - 10, " (deleted)"))
            self[len - 10] = 0;
    }
    /* our askpass: ssh runs "<self> --askpass PROMPT"; a tiny script passes the option */
    char script[1100], env1[1200], port[16], to[200];
    snprintf(script, sizeof script, "%s/.cache/aicove/askpass", getenv("HOME") ? getenv("HOME") : "");
    sx_mkdirs_for(script, 0755);
    FILE *s = fopen(script, "we");
    if (!s) {
        wiz_say(_("The password window can't be set up."));
        return;
    }
    fprintf(s, "#!/bin/sh\nexec '%s' --askpass \"$1\"\n", self);
    fclose(s);
    chmod(script, 0700);
    snprintf(env1, sizeof env1, "SSH_ASKPASS=%s", script);
    snprintf(port, sizeof port, "%d", W.port_n);
    target(to, sizeof to);
    char *argv[] = { "env", env1, "SSH_ASKPASS_REQUIRE=force", "ssh", "-o", "StrictHostKeyChecking=yes",
                     "-o", "PubkeyAuthentication=no", "-o", "PreferredAuthentications=password,keyboard-interactive",
                     "-o", "NumberOfPasswordPrompts=1", "-o", "ConnectTimeout=10", "-p", port, to,
                     "umask 077; mkdir -p ~/.ssh; k=$(cat); grep -qxF \"$k\" ~/.ssh/authorized_keys 2>/dev/null || "
                     "printf '%s\\n' \"$k\" >> ~/.ssh/authorized_keys",
                     NULL };
    wiz_say(_("Putting AIcove's key there: type that machine's password in the window that opens."));
    if (sx_run_async(sys_app(), argv, W.key, NULL, SX_RUN_STDERR, wiz_copied, (void *) (uintptr_t) W.gen) < 0)
        wiz_say(_("ssh couldn't be started."));
}

/* 2a: does a key work already (yours, or the agent's)? */
static void wiz_key_tried(SxApp *app, int code, const char *out, void *data)
{
    (void) app; (void) out;
    unsigned gen = (unsigned) (uintptr_t) data;
    if (!wiz_here(gen))
        return;
    W.key_works = code == 0;
    if (W.key_works)
        wiz_finish();
    else
        wiz_copy_key();
}

static void wiz_trust(void)
{
    char path[1024];
    home_file(".ssh/known_hosts", path, sizeof path);
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0 || write(fd, W.scan, strlen(W.scan)) != (ssize_t) strlen(W.scan)) {
        if (fd >= 0)
            close(fd);
        wiz_say(_("~/.ssh/known_hosts can't be written."));
        return;
    }
    close(fd);
    W.step = W_WORKING;
    sx_widget_disable(W.go, 1);
    wiz_say(_("Connecting …"));
    char port[16], to[200];
    snprintf(port, sizeof port, "%d", W.port_n);
    target(to, sizeof to);
    char *argv[] = { "ssh", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=yes", "-o", "ConnectTimeout=8",
                     "-p", port, to, "true", NULL };
    if (sx_run_async(sys_app(), argv, NULL, NULL, SX_RUN_STDERR, wiz_key_tried, (void *) (uintptr_t) W.gen) < 0)
        wiz_say(_("ssh couldn't be started."));
}

/* 1: its key fetched: the fingerprint to compare */
static void wiz_scanned(SxApp *app, int code, const char *out, void *data)
{
    (void) app;
    unsigned gen = (unsigned) (uintptr_t) data;
    if (!wiz_here(gen))
        return;
    W.scan[0] = 0;
    for (const char *l = out ? out : ""; *l;) {     /* its key lines (not ssh-keyscan's # comments) */
        const char *e = strchr(l, '\n');
        size_t len = e ? (size_t) (e - l) + 1 : strlen(l);
        if (*l != '#' && len > 1 && strlen(W.scan) + len < sizeof W.scan)
            strncat(W.scan, l, len);
        l += len;
    }
    sx_widget_disable(W.go, 0);
    if (code != 0 || !W.scan[0]) {
        W.step = W_START;
        wiz_say(_("No answer from that address: is it on, and does it run an ssh server?"));
        return;
    }
    if (W.scan[strlen(W.scan) - 1] != '\n')
        strncat(W.scan, "\n", sizeof W.scan - strlen(W.scan) - 1);
    char *fp = NULL;
    char *argv[] = { "ssh-keygen", "-l", "-f", "-", NULL };
    sx_run(argv, W.scan, NULL, SX_RUN_STDERR, &fp);
    /* the one to compare: ED25519 (what every OpenSSH has), else the first; "SHA256:… (ED25519)" */
    char one[300] = "", pick[300] = "";
    for (const char *l = fp ? fp : ""; *l;) {
        const char *e = strchr(l, '\n');
        size_t len = e ? (size_t) (e - l) : strlen(l);
        char line[400];
        snprintf(line, sizeof line, "%.*s", (int) (len < 399 ? len : 399), l);
        char bits[16], hash[200], rest[200];
        if (sscanf(line, "%15s %199s %199[^\n]", bits, hash, rest) == 3) {
            const char *kind = strrchr(rest, '(');
            snprintf(one, sizeof one, "%s %s", hash, kind ? kind : "");
            if (!*pick || (kind && !strcmp(kind, "(ED25519)")))
                snprintf(pick, sizeof pick, "%s", one);
        }
        l = e ? e + 1 : l + len;
    }
    sx_run_free(fp);
    char text[1500];
    snprintf(text, sizeof text, "%s\n%s\n\n%s", _("Its key (on that machine, ssh-keygen -lf "
                                                  "/etc/ssh/ssh_host_ed25519_key.pub shows the same):"),
             pick, _("If that's the machine you mean: Yes, that's it."));
    sx_para_set(W.finger, text);
    sx_button_set_text(W.go, _("Yes, that's it"));
    W.step = W_CONFIRM;
    wiz_say("");
    sx_window_relayout(form_window(sys_dialog_form(W.d)));
}

static void wiz_go(SxWidget *w, void *data)
{
    (void) w; (void) data;
    if (W.step == W_CONFIRM) {
        wiz_trust();
        return;
    }
    if (W.step != W_START)
        return;
    snprintf(W.host, sizeof W.host, "%s", sx_entry_get(W.name));
    snprintf(W.addr, sizeof W.addr, "%s", sx_entry_get(W.address));
    snprintf(W.usr, sizeof W.usr, "%s", sx_entry_get(W.user));
    W.port_n = atoi(sx_entry_get(W.port));
    if (!plain(W.host, ".-_")) {
        wiz_say(_("A name: letters, digits, . - _ (e.g. gpubox)."));
        return;
    }
    for (int k = 0; k < P.n; k++)
        if (!strcmp(P.h[k].name, W.host)) {
            wiz_say(_("That name is in ~/.ssh/config already: + in the list puts it into AIcove."));
            return;
        }
    if (!plain(W.addr, ".-_:[]")) {
        wiz_say(_("The address: an IP address (192.168.1.50) or a name (box.local)."));
        return;
    }
    if (!plain(W.usr, ".-_")) {
        wiz_say(_("The user name on that machine."));
        return;
    }
    if (W.port_n <= 0 || W.port_n > 65535)
        W.port_n = 22;
    char port[16];
    snprintf(port, sizeof port, "%d", W.port_n);
    char *argv[] = { "ssh-keyscan", "-T", "5", "-p", port, W.addr, NULL };
    W.step = W_SCANNING;
    sx_widget_disable(W.go, 1);
    wiz_say(_("Asking the machine for its key …"));
    if (sx_run_async(sys_app(), argv, NULL, NULL, SX_RUN_QUIET, wiz_scanned, (void *) (uintptr_t) W.gen) < 0) {
        W.step = W_START;
        sx_widget_disable(W.go, 0);
        wiz_say(_("ssh-keyscan couldn't be started (is OpenSSH installed?)."));
    }
}

static void wiz_cancel(SxWidget *w, void *data)
{
    (void) w;
    sys_dialog_close(data);
}

static void on_add(SxWidget *w, void *d)
{
    (void) w; (void) d;
    if (W.d) {
        sys_dialog_raise(W.d);
        return;
    }
    static unsigned gens;
    memset(&W, 0, sizeof W);
    W.gen = ++gens;
    W.d = sys_dialog_new(N_("Add a machine"),
                         N_("A computer on your network (a GPU box, another PC) that AIcove can use. It needs an ssh "
                            "server, and AIcove or slynx for its models, or a server that runs there by itself."),
                         580, 480, wiz_gone, NULL);
    SysForm *f = sys_dialog_form(W.d);
    SxWindow *win = form_window(f);
    W.name = sx_entry_new(win, "", _("a short name: gpubox"));
    form_row(f, N_("Name"), W.name);
    W.address = sx_entry_new(win, "", _("192.168.1.50 or box.local"));
    form_row(f, N_("Address"), W.address);
    const char *me = getenv("USER");
    W.user = sx_entry_new(win, me ? me : "", _("your user there"));
    form_row(f, N_("User"), W.user);
    W.port = sx_entry_new(win, "22", NULL);
    form_row(f, N_("ssh port"), W.port);
    W.finger = sx_para_new(win, "", SX_LABEL_NORMAL);
    form_wide(f, W.finger);
    sys_dialog_button(W.d, _("Cancel"), SX_BUTTON_NORMAL, wiz_cancel);
    W.go = sys_dialog_button(W.d, _("Connect"), SX_BUTTON_ACCENT, wiz_go);
    sys_dialog_ready(W.d);
}

static void build(SysForm *f)
{
    SxWindow *win = form_window(f);
    memset(&P, 0, sizeof P);
    P.form = f;
    P.token = form_token(f);
    P.picked = -1;
    form_full_width(f);
    form_show_apply(f, 0);
    form_text(f, _("Other computers whose models, image servers, voices and web search AIcove can use, e.g. a "
                   "GPU box. They come from your ssh settings (~/.ssh/config). AIcove reaches them with ssh and "
                   "a key (never a password), starts things there and brings them here through an ssh tunnel, "
                   "so nothing goes over the network unencrypted. The other machine needs AIcove or slynx, or a server "
                   "that runs there by itself (llama-server, LM Studio, Ollama, Forge, SearXNG …): that one is used "
                   "as it is, never started or stopped from here."));
    P.head = sx_label_new(win, "", SX_LABEL_HEADING);
    P.check = sx_button_new(win, _("Ask them all again"), SX_BUTTON_NORMAL);
    P.add = sx_button_new(win, _("Add a machine…"), SX_BUTTON_ACCENT);
    sx_widget_on_change(P.check, on_check, NULL);
    sx_widget_on_change(P.add, on_add, NULL);
    SxWidget *top[] = { P.check, P.add };
    form_item(f, P.head, top, 2);
    form_group(f, G_NONE);
    form_heading(f, N_("such empty"));
    form_text(f, _("No machines in ~/.ssh/config yet: Add a machine… connects one."));
    form_group(f, G_LIST);
    P.list = sx_list_new(win, NULL, 0, -1);
    sx_widget_on_change(P.list, on_pick, NULL);
    sx_list_on_action(P.list, on_action, NULL);
    form_fill(f, P.list, 160, 140);
    P.details = sx_para_new(win, "", SX_LABEL_NORMAL);
    form_wide(f, P.details);
    form_group(f, 0);
}

static void load(SysForm *f)
{
    (void) f;
    read_machines();
    for (int k = 0; k < P.n; k++)
        if (P.used[k])
            ask(k);
    for (int k = 0; k < P.n && P.picked < 0; k++)
        if (P.used[k])
            P.picked = k;
    fill();
}

/* The other AI tabs' first line: the other machines in use (their models and helpers are in these
 * lists too), and the way to this tab, where + puts one in use: without it nobody finds out that
 * other machines can be used at all */
static void to_machines(SxWidget *w, void *d)
{
    (void) w;
    (void) d;
    sys_go("ai/machines");
}

void machines_line(SysForm *f)
{
    SxWindow *win = form_window(f);
    char hosts[16][64], text[1200];
    int n = remote_machines(hosts, 16);
    if (!n) {
        snprintf(text, sizeof text, "%s", _("Other machines: none in use."));
    } else {
        size_t l = (size_t) snprintf(text, sizeof text, "%s", _("Also from other machines:"));
        for (int i = 0; i < n && l < sizeof text - 80; i++)
            l += (size_t) snprintf(text + l, sizeof text - l, "%s 🖥 %s", i ? "," : "", hosts[i]);
    }
    SxWidget *what = sx_label_new(win, text, SX_LABEL_DIM);
    SxWidget *go = sx_button_new(win, _("Machines…"), SX_BUTTON_NORMAL);
    sx_widget_on_change(go, to_machines, NULL);
    SxWidget *c[] = { go };
    form_item(f, what, c, 1);
}

const SysPage page_machines = {
    .area = N_("AI"),
    /* TRANSLATORS: Settings → Machines: other computers AIcove uses */
    .name = N_("Machines"),
    .id = "machines",
    .words = "machines computers ssh remote gpu box server network other",
    .about = N_("Other computers AIcove can use: their models, pictures, voices and search."),
    .build = build,
    .load = load,
};
