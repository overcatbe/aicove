/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Your servers: the ones ~/.ssh/config names (millerSX's Computer column, Connect to server…), and
 * which of them you'd rather not see there. ~/.ssh/config is only read, never written.
 *
 * Hidden by default: the git hosts (github.com, gitlab.com, codeberg.org …), whose ssh only speaks
 * git, so a folder there can't be opened. ~/.config/slynx/servers.conf holds what you changed:
 * "hide NAME" or "show NAME", one per line (slynxsys → millerSX → Hidden servers). */
#include "slynx.h"
#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* the servers you reach with `ssh name`: the Host lines of ~/.ssh/config (not patterns: * ? !), each
 * with what it really is (user@hostname, as far as the config says). Only read, never written. */
int sx_ssh_servers(char (*names)[128], char (*where)[256], int max)
{
    const char *home = getenv("HOME");
    char fn[PATH_MAX];
    snprintf(fn, sizeof fn, "%s/.ssh/config", home ? home : "");
    FILE *f = fopen(fn, "r");
    if (!f)
        return 0;
    int n = 0, first = 0;               /* the hosts of the block being read: names[first..n) */
    char line[1024], user[128] = "", host[128] = "";
    for (;;) {
        int more = fgets(line, sizeof line, f) != NULL;
        char *p = line;
        while (more && isspace((unsigned char) *p))
            p++;
        char key[32] = "", *val = p;
        if (more) {
            size_t k = strcspn(p, " \t=");
            snprintf(key, sizeof key, "%.*s", (int) k, p);
            val = p + k;
            while (*val == ' ' || *val == '\t' || *val == '=')
                val++;
            val[strcspn(val, "\r\n#")] = 0;
            for (size_t e = strlen(val); e && isspace((unsigned char) val[e - 1]); )
                val[--e] = 0;
        }
        if (!more || !strcasecmp(key, "Host") || !strcasecmp(key, "Match")) {
            for (int i = first; i < n; i++)     /* the block before is complete */
                snprintf(where[i], 256, "%s%s%s", user, *user ? "@" : "", *host ? host : names[i]);
            user[0] = host[0] = 0;
            first = n;
            if (!more)
                break;
            if (strcasecmp(key, "Host"))
                continue;
            /* one row per server: its first name ("Host myserver myserver.example.org" is one server) */
            for (char *save = NULL, *w = strtok_r(val, " \t", &save); w && n < max; w = strtok_r(NULL, " \t", &save))
                if (!strpbrk(w, "*?!") && strlen(w) < 128) {
                    snprintf(names[n++], 128, "%s", w);
                    break;
                }
        } else if (!strcasecmp(key, "HostName")) {
            snprintf(host, sizeof host, "%.120s", val);
        } else if (!strcasecmp(key, "User")) {
            snprintf(user, sizeof user, "%.120s", val);
        }
    }
    fclose(f);
    return n;
}

static const char *const GIT_HOSTS[] = {
    "github.com", "ssh.github.com", "gitlab.com", "altssh.gitlab.com", "codeberg.org", "bitbucket.org",
    "altssh.bitbucket.org", "git.sr.ht", "ssh.dev.azure.com", "vs-ssh.visualstudio.com", NULL
};

static void conf_file(char *out, size_t n)
{
    sx_config_path("slynx/servers.conf", out, n);
}

/* what servers.conf says about name: 1 hide, 0 show, -1 nothing */
static int said(const char *name)
{
    char fn[PATH_MAX], line[300];
    conf_file(fn, sizeof fn);
    FILE *f = fopen(fn, "r");
    int r = -1;
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "hide ", 5) && !strcmp(line + 5, name))
            r = 1;
        else if (!strncmp(line, "show ", 5) && !strcmp(line + 5, name))
            r = 0;
    }
    if (f)
        fclose(f);
    return r;
}

int sx_server_git_host(const char *name, const char *where)
{
    const char *at = where ? strrchr(where, '@') : NULL, *host = at ? at + 1 : where;
    for (int i = 0; GIT_HOSTS[i]; i++)
        if (!strcasecmp(name, GIT_HOSTS[i]) || (host && !strcasecmp(host, GIT_HOSTS[i])))
            return 1;
    return 0;
}

int sx_server_hidden(const char *name, const char *where)
{
    int s = said(name);
    return s >= 0 ? s : sx_server_git_host(name, where);
}

void sx_server_set_hidden(const char *name, int hide)
{
    char fn[PATH_MAX], tmp[PATH_MAX + 8], line[300];
    conf_file(fn, sizeof fn);
    snprintf(tmp, sizeof tmp, "%s.new", fn);
    sx_mkdirs_for(fn, 0755);            /* a fresh install has no ~/.config/slynx yet */
    FILE *in = fopen(fn, "r"), *out = fopen(tmp, "w");
    if (!out) {
        if (in)
            fclose(in);
        return;
    }
    while (in && fgets(line, sizeof line, in)) {    /* every line but this server's */
        char l[300];
        snprintf(l, sizeof l, "%s", line);
        l[strcspn(l, "\r\n")] = 0;
        if ((!strncmp(l, "hide ", 5) || !strncmp(l, "show ", 5)) && !strcmp(l + 5, name))
            continue;
        fputs(line, out);
    }
    if (in)
        fclose(in);
    fprintf(out, "%s %s\n", hide ? "hide" : "show", name);
    if (fclose(out) != 0 || rename(tmp, fn) != 0)
        remove(tmp);
}
