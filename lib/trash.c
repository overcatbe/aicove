/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Into the trash, the freedesktop way (so Thunar's, millerX's and millerSX's trash show it and
 * can put it back): on the home's disk ~/.local/share/Trash, on another disk its own .Trash-UID at
 * its top; files/NAME and info/NAME.trashinfo (where it was, when). sx_trash: 0 done. */
#define _GNU_SOURCE
#include "slynx.h"
#include <ctype.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* a trash folder we may put things into or read from. closed (a disk's .Trash-UID, the spec's own
 * check): a real folder, not a link, ours, nobody else may look in or write (0700); someone else's
 * .Trash-1000 made ahead on a stick would otherwise get our files. Not closed (the home's: a link
 * in your own home is yours): a folder, ours */
int sx_trash_dir_ok(const char *dir, int closed)
{
    struct stat st;
    if (closed)
        return lstat(dir, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 077);
    return stat(dir, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == getuid();
}

static const char *base_of(const char *p)
{
    const char *b = strrchr(p, '/');
    return b && b[1] ? b + 1 : p;
}

/* the trash on the same disk as path: the home's, or the disk's own .Trash-UID at its top */
static int trash_dir(const char *path, char *out, size_t n, char *top, size_t tn)
{
    struct stat sp, sh;
    const char *home = getenv("HOME");
    const char *xdg = getenv("XDG_DATA_HOME");
    char hd[PATH_MAX];
    if (xdg && *xdg)
        snprintf(hd, sizeof hd, "%s/Trash", xdg);
    else
        snprintf(hd, sizeof hd, "%s/.local/share/Trash", home ? home : "");
    if (lstat(path, &sp) != 0)
        return -1;
    if (home && stat(home, &sh) == 0 && sh.st_dev == sp.st_dev) {
        snprintf(out, n, "%s", hd);
        top[0] = 0;
        return sx_mkdirs(out, 0700);
    }
    /* the disk's top (where it is mounted): the highest folder above path still on its disk */
    char t[PATH_MAX], up[PATH_MAX];
    snprintf(t, sizeof t, "%s", path);
    for (;;) {
        snprintf(up, sizeof up, "%s", t);
        char *s = strrchr(up, '/');
        if (!s)
            break;
        if (s == up)
            up[1] = 0;
        else
            *s = 0;
        struct stat st;
        if (!strcmp(up, t) || stat(up, &st) != 0 || st.st_dev != sp.st_dev)
            break;
        snprintf(t, sizeof t, "%s", up);
        if (!strcmp(t, "/"))
            break;
    }
    snprintf(top, tn, "%s", t);
    snprintf(out, n, "%s/.Trash-%u", strcmp(top, "/") ? top : "", (unsigned) getuid());
    if (sx_mkdirs(out, 0700) != 0)
        return -1;
    return sx_trash_dir_ok(out, 1) ? 0 : -1;    /* one that was there already: ours and closed, or not used */
}

int sx_trash(const char *path)
{
    char tr[PATH_MAX], top[PATH_MAX];
    if (trash_dir(path, tr, sizeof tr, top, sizeof top) != 0)
        return -1;
    char files[PATH_MAX + 16], info[PATH_MAX + 16];
    snprintf(files, sizeof files, "%s/files", tr);
    snprintf(info, sizeof info, "%s/info", tr);
    if (sx_mkdirs(files, 0700) || sx_mkdirs(info, 0700))
        return -1;
    if (!sx_trash_dir_ok(files, *top != 0) || !sx_trash_dir_ok(info, *top != 0))
        return -1;                      /* a link or someone else's inside it: not used */
    /* a free name in the trash: the info file is made first (O_EXCL), so two can't take it */
    char name[NAME_MAX + 1], ip[PATH_MAX + 300], fp[PATH_MAX + 300];
    int fd = -1;
    for (int k = 1; k < 100000 && fd < 0; k++) {
        if (k == 1)
            snprintf(name, sizeof name, "%s", base_of(path));
        else
            snprintf(name, sizeof name, "%.200s.%d", base_of(path), k);
        snprintf(ip, sizeof ip, "%s/%s.trashinfo", info, name);
        snprintf(fp, sizeof fp, "%s/%s", files, name);
        if (access(fp, F_OK) == 0)
            continue;
        fd = open(ip, O_WRONLY | O_CREAT | O_EXCL, 0600);
    }
    if (fd < 0)
        return -1;
    /* Path=: full and %-encoded (on another disk: from the disk's top) */
    const char *rel = *top && strcmp(top, "/") ? path + strlen(top) + 1 : path;
    char enc[PATH_MAX * 3];
    char *o = enc;
    for (const unsigned char *p = (const unsigned char *) rel; *p && o < enc + sizeof enc - 4; p++)
        o += (isalnum(*p) || strchr("-._~/", *p)) ? sprintf(o, "%c", *p) : sprintf(o, "%%%02X", *p);
    *o = 0;
    char when[32];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%S", &tm);
    dprintf(fd, "[Trash Info]\nPath=%s\nDeletionDate=%s\n", enc, when);
    close(fd);
    if (rename(path, fp) != 0) {
        unlink(ip);
        return -1;
    }
    return 0;
}

