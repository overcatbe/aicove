/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A notice when a job is done: the freedesktop.org way (org.freedesktop.Notifications on the
 * session D-Bus), so slynxnote shows it as a bubble. A job runs from cron, which doesn't know the
 * desktop's bus: its address is then taken from slynxnote's own environment (yours, it runs with the
 * desktop); no desktop, no notice. */
#define _GNU_SOURCE
#include "notice.h"
#include <dbus/dbus.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>

/* a variable of the desktop's (DBUS_SESSION_BUS_ADDRESS, DISPLAY …): ours, else slynxnote's (else
 * slynx-wm's): cron gives a job none of them */
static int desktop_env(const char *key, char *out, size_t n)
{
    const char *env = getenv(key);
    size_t kl = strlen(key);
    if (env && *env) {
        snprintf(out, n, "%s", env);
        return 1;
    }
    static const char *const WHO[] = { "slynxnote", "slynx-wm", NULL };
    for (int w = 0; WHO[w]; w++) {
        DIR *d = opendir("/proc");
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (e->d_name[0] < '1' || e->d_name[0] > '9')
                continue;
            char path[300], comm[64] = "";
            struct stat st;
            snprintf(path, sizeof path, "/proc/%s", e->d_name);
            if (stat(path, &st) || st.st_uid != getuid())
                continue;
            snprintf(path, sizeof path, "/proc/%s/comm", e->d_name);
            FILE *f = fopen(path, "re");
            if (!f)
                continue;
            if (!fgets(comm, sizeof comm, f))
                *comm = 0;
            fclose(f);
            comm[strcspn(comm, "\n")] = 0;
            if (strcmp(comm, WHO[w]))
                continue;
            snprintf(path, sizeof path, "/proc/%s/environ", e->d_name);
            if (!(f = fopen(path, "re")))
                continue;
            char var[1024];
            size_t k = 0;
            int c, found = 0;
            while ((c = fgetc(f)) != EOF && !found) {
                if (c) {
                    if (k < sizeof var - 1)
                        var[k++] = (char) c;
                    continue;
                }
                var[k] = 0;
                k = 0;
                if (!strncmp(var, key, kl) && var[kl] == '=') {
                    snprintf(out, n, "%s", var + kl + 1);
                    found = 1;
                }
            }
            fclose(f);
            if (found) {
                closedir(d);
                return 1;
            }
        }
        if (d)
            closedir(d);
    }
    return 0;
}

static int bus_address(char *out, size_t n)
{
    return desktop_env("DBUS_SESSION_BUS_ADDRESS", out, n);
}

/* the notice; open (persona/chat, NULL none): a click on it opens that chat, waited for while it
 * shows (at most ten minutes) */
static int send_it(const char *summary, const char *body, const char *open);

int notice_send(const char *summary, const char *body)
{
    return send_it(summary, body, NULL);
}

int notice_send_open(const char *summary, const char *body, const char *open)
{
    return send_it(summary, body, open);
}

/* aicove --open … started on the desktop (cron's job has no DISPLAY of its own), not waited for */
static void open_chat(const char *what)
{
    static const char *const KEYS[] = { "DISPLAY", "XAUTHORITY", "XDG_RUNTIME_DIR", "DBUS_SESSION_BUS_ADDRESS" };
    char vals[4][1024];
    for (int i = 0; i < 4; i++)
        if (!desktop_env(KEYS[i], vals[i], sizeof vals[i]))
            *vals[i] = 0;
    pid_t pid = fork();
    if (pid != 0)
        return;
    setsid();
    if (fork() != 0)                    /* the grandchild runs it: nobody to wait for it */
        _exit(0);
    for (int i = 0; i < 4; i++)
        if (*vals[i])
            setenv(KEYS[i], vals[i], 1);
    int null = open("/dev/null", O_RDWR);
    if (null >= 0) {
        dup2(null, 0);
        dup2(null, 1);
        dup2(null, 2);
    }
    execlp("aicove", "aicove", "--open", what, (char *) NULL);
    _exit(127);
}

static int send_it(const char *summary, const char *body, const char *open_what)
{
    char addr[1024];
    if (!bus_address(addr, sizeof addr))
        return 0;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *c = dbus_connection_open_private(addr, &err);
    if (!c || !dbus_bus_register(c, &err)) {
        dbus_error_free(&err);
        if (c) {
            dbus_connection_close(c);
            dbus_connection_unref(c);
        }
        return 0;
    }
    DBusMessage *m = dbus_message_new_method_call("org.freedesktop.Notifications", "/org/freedesktop/Notifications",
                                                  "org.freedesktop.Notifications", "Notify");
    const char *app = "AIcove", *icon = "system-run";
    dbus_uint32_t replaces = 0;
    dbus_int32_t timeout = open_what ? 30000 : 10000;   /* one to click stays a little longer */
    DBusMessageIter it, arr, d;
    dbus_message_iter_init_append(m, &it);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &app);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_UINT32, &replaces);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &icon);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &summary);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &body);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "s", &arr);
    if (open_what) {                    /* a click on it: "default" */
        const char *k = "default", *label = "Open the chat";
        dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &k);
        dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &label);
    }
    dbus_message_iter_close_container(&it, &arr);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &d);
    dbus_message_iter_close_container(&it, &d);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &timeout);
    if (!open_what) {
        dbus_message_set_no_reply(m, TRUE);
        dbus_connection_send(c, m, NULL);
        dbus_connection_flush(c);
        dbus_message_unref(m);
    } else {                            /* its number, then its click (or its end) waited for */
        dbus_bus_add_match(c, "type='signal',interface='org.freedesktop.Notifications'", NULL);
        DBusMessage *r = dbus_connection_send_with_reply_and_block(c, m, 5000, &err);
        dbus_message_unref(m);
        dbus_uint32_t id = 0;
        if (!r || !dbus_message_get_args(r, &err, DBUS_TYPE_UINT32, &id, DBUS_TYPE_INVALID))
            id = 0;
        if (r)
            dbus_message_unref(r);
        dbus_error_free(&err);
        time_t until = time(NULL) + 600;
        while (id && time(NULL) < until && dbus_connection_read_write(c, 1000)) {
            DBusMessage *s;
            while (id && (s = dbus_connection_pop_message(c))) {
                dbus_uint32_t sid = 0;
                const char *key = NULL;
                if (dbus_message_is_signal(s, "org.freedesktop.Notifications", "ActionInvoked") &&
                    dbus_message_get_args(s, NULL, DBUS_TYPE_UINT32, &sid, DBUS_TYPE_STRING, &key, DBUS_TYPE_INVALID) &&
                    sid == id) {
                    if (key && !strcmp(key, "default"))
                        open_chat(open_what);
                    id = 0;
                } else if (dbus_message_is_signal(s, "org.freedesktop.Notifications", "NotificationClosed") &&
                           dbus_message_get_args(s, NULL, DBUS_TYPE_UINT32, &sid, DBUS_TYPE_INVALID) && sid == id) {
                    id = 0;
                }
                dbus_message_unref(s);
            }
        }
    }
    dbus_connection_close(c);
    dbus_connection_unref(c);
    return 1;
}
