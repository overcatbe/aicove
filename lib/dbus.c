/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A D-Bus connection in the program's main loop (before: the same read, dispatch, flush written
 * out seven times, in slynx-keyring, its two agents, slynxnote, slynx-power twice, slynxsys's
 * Bluetooth):
 *
 *   sx_dbus_watch(app, conn, lost)   what comes on conn is dispatched as it comes (its filters and
 *                                    object paths answer), what we send goes out. When the bus goes
 *                                    away, it's no longer watched and lost(app) is told (NULL: nobody)
 *
 * Only a program that calls it needs libdbus (libslynx is a static library). */
#include "slynx.h"
#include <dbus/dbus.h>
#include <stdlib.h>

typedef struct {
    DBusConnection *c;
    int fd;
    void (*lost)(SxApp *app);
} Watch;

static void ready(SxApp *app, void *data)
{
    Watch *w = data;
    if (!dbus_connection_read_write(w->c, 0)) {     /* the bus is gone: no more spinning on it */
        sx_unwatch(app, w->fd);
        void (*lost)(SxApp *) = w->lost;
        free(w);
        if (lost)
            lost(app);
        return;
    }
    while (dbus_connection_dispatch(w->c) == DBUS_DISPATCH_DATA_REMAINS)
        ;
    dbus_connection_flush(w->c);
}

int sx_dbus_watch(SxApp *app, struct DBusConnection *c, void (*lost)(SxApp *app))
{
    int fd = -1;
    if (!app || !c || !dbus_connection_get_unix_fd(c, &fd) || fd < 0)
        return 0;
    Watch *w = malloc(sizeof *w);
    if (!w)
        return 0;
    *w = (Watch) { c, fd, lost };
    if (!sx_watch(app, fd, ready, w)) {
        free(w);
        return 0;
    }
    return 1;
}
