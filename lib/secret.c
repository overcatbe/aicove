/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Passwords through the Secret Service (org.freedesktop.secrets on the session bus): on slynx
 * that is slynx-keyring; elsewhere whatever answers (gnome-keyring, KWallet, KeePassXC). One client
 * for every slynx program (before: Chromium's secret only, in slynxsys's passio.c).
 *
 *   sx_secret_get(attrs, out, n)              the first unlocked item with these attributes
 *   sx_secret_store(label, attrs, secret)     an item in the default collection (replacing one alike)
 *   sx_secret_clear(attrs)                    every item with these attributes gone
 *
 * attrs: key, value, key, value, …, NULL. A "plain" session: the bus is this machine's own and only
 * yours. Nothing answers, or the collection is locked: 0, and the program asks you instead. Secrets
 * live in memory only as long as needed; the caller wipes its copy. */
#include "slynx.h"
#include <dbus/dbus.h>
#include <stdio.h>
#include <string.h>

#define SS_DEST "org.freedesktop.secrets"
#define SS_PATH "/org/freedesktop/secrets"
#define SS_IFACE "org.freedesktop.Secret.Service"

static DBusConnection *bus(void)
{
    DBusConnection *c = dbus_bus_get(DBUS_BUS_SESSION, NULL);
    if (c)
        dbus_connection_set_exit_on_disconnect(c, FALSE);
    return c;
}

/* a plain session; its path into sess, 0 if nothing answers */
static int open_session(DBusConnection *c, char *sess, size_t n)
{
    DBusMessage *m = dbus_message_new_method_call(SS_DEST, SS_PATH, SS_IFACE, "OpenSession");
    DBusMessageIter it, v;
    const char *alg = "plain", *empty = "";
    dbus_message_iter_init_append(m, &it);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &alg);
    dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "s", &v);
    dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &empty);
    dbus_message_iter_close_container(&it, &v);
    DBusMessage *r = dbus_connection_send_with_reply_and_block(c, m, 5000, NULL);
    dbus_message_unref(m);
    *sess = 0;
    if (!r)
        return 0;
    DBusMessageIter ri;
    if (dbus_message_iter_init(r, &ri)) {
        dbus_message_iter_next(&ri);                    /* the output variant */
        if (dbus_message_iter_get_arg_type(&ri) == DBUS_TYPE_OBJECT_PATH) {
            const char *s;
            dbus_message_iter_get_basic(&ri, &s);
            snprintf(sess, n, "%s", s);
        }
    }
    dbus_message_unref(r);
    return *sess != 0;
}

static void close_session(DBusConnection *c, const char *sess)
{
    DBusMessage *m = dbus_message_new_method_call(SS_DEST, sess, "org.freedesktop.Secret.Session", "Close");
    dbus_message_set_no_reply(m, TRUE);
    dbus_connection_send(c, m, NULL);
    dbus_message_unref(m);
    dbus_connection_flush(c);
}

static void put_attrs(DBusMessageIter *it, const char *const *attrs)
{
    DBusMessageIter d, e;
    dbus_message_iter_open_container(it, DBUS_TYPE_ARRAY, "{ss}", &d);
    for (int i = 0; attrs && attrs[i] && attrs[i + 1]; i += 2) {
        dbus_message_iter_open_container(&d, DBUS_TYPE_DICT_ENTRY, NULL, &e);
        dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &attrs[i]);
        dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &attrs[i + 1]);
        dbus_message_iter_close_container(&d, &e);
    }
    dbus_message_iter_close_container(it, &d);
}

/* SearchItems: the unlocked items' paths (up to max), how many */
static int search(DBusConnection *c, const char *const *attrs, char out[][256], int max)
{
    DBusMessage *m = dbus_message_new_method_call(SS_DEST, SS_PATH, SS_IFACE, "SearchItems");
    DBusMessageIter it;
    dbus_message_iter_init_append(m, &it);
    put_attrs(&it, attrs);
    DBusMessage *r = dbus_connection_send_with_reply_and_block(c, m, 5000, NULL);
    dbus_message_unref(m);
    if (!r)
        return 0;
    int n = 0;
    DBusMessageIter ri, arr;
    if (dbus_message_iter_init(r, &ri) && dbus_message_iter_get_arg_type(&ri) == DBUS_TYPE_ARRAY) {
        dbus_message_iter_recurse(&ri, &arr);           /* the unlocked ones */
        while (n < max && dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_OBJECT_PATH) {
            const char *p;
            dbus_message_iter_get_basic(&arr, &p);
            snprintf(out[n++], 256, "%s", p);
            dbus_message_iter_next(&arr);
        }
    }
    dbus_message_unref(r);
    return n;
}

int sx_secret_get(const char *const *attrs, char *out, size_t n)
{
    *out = 0;
    DBusConnection *c = bus();
    char sess[256], items[1][256];
    if (!c || !open_session(c, sess, sizeof sess))
        return 0;
    int ok = 0;
    if (search(c, attrs, items, 1) == 1) {
        /* Item.GetSecret(session) → (o session, ay params, ay value, s type) */
        DBusMessage *m = dbus_message_new_method_call(SS_DEST, items[0], "org.freedesktop.Secret.Item", "GetSecret");
        const char *sp = sess;
        dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &sp, DBUS_TYPE_INVALID);
        DBusMessage *r = dbus_connection_send_with_reply_and_block(c, m, 5000, NULL);
        dbus_message_unref(m);
        DBusMessageIter ri, st, bytes;
        if (r && dbus_message_iter_init(r, &ri) && dbus_message_iter_get_arg_type(&ri) == DBUS_TYPE_STRUCT) {
            dbus_message_iter_recurse(&ri, &st);
            dbus_message_iter_next(&st);                /* parameters */
            dbus_message_iter_next(&st);                /* the value */
            if (dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_ARRAY) {
                dbus_message_iter_recurse(&st, &bytes);
                const unsigned char *b;
                int bl = 0;
                dbus_message_iter_get_fixed_array(&bytes, &b, &bl);
                if (bl > 0 && (size_t) bl < n) {
                    memcpy(out, b, (size_t) bl);
                    out[bl] = 0;
                    ok = 1;
                }
            }
        }
        if (r)
            dbus_message_unref(r);
    }
    close_session(c, sess);
    return ok;
}

int sx_secret_store(const char *label, const char *const *attrs, const char *secret)
{
    DBusConnection *c = bus();
    char sess[256];
    if (!c || !secret || !open_session(c, sess, sizeof sess))
        return 0;
    /* Collection.CreateItem(a{sv} properties, (o session, ay params, ay value, s type) secret,
     * b replace) → (o item, o prompt); a prompt ("/" when none) means it is locked: given up */
    DBusMessage *m = dbus_message_new_method_call(SS_DEST, "/org/freedesktop/secrets/aliases/default",
                                                  "org.freedesktop.Secret.Collection", "CreateItem");
    DBusMessageIter it, props, e, v, st, arr;
    dbus_message_iter_init_append(m, &it);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &props);
    const char *kl = "org.freedesktop.Secret.Item.Label", *ka = "org.freedesktop.Secret.Item.Attributes";
    dbus_message_iter_open_container(&props, DBUS_TYPE_DICT_ENTRY, NULL, &e);
    dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &kl);
    dbus_message_iter_open_container(&e, DBUS_TYPE_VARIANT, "s", &v);
    dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &label);
    dbus_message_iter_close_container(&e, &v);
    dbus_message_iter_close_container(&props, &e);
    dbus_message_iter_open_container(&props, DBUS_TYPE_DICT_ENTRY, NULL, &e);
    dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &ka);
    dbus_message_iter_open_container(&e, DBUS_TYPE_VARIANT, "a{ss}", &v);
    put_attrs(&v, attrs);
    dbus_message_iter_close_container(&e, &v);
    dbus_message_iter_close_container(&props, &e);
    dbus_message_iter_close_container(&it, &props);
    dbus_message_iter_open_container(&it, DBUS_TYPE_STRUCT, NULL, &st);
    const char *sp = sess, *type = "text/plain";
    dbus_message_iter_append_basic(&st, DBUS_TYPE_OBJECT_PATH, &sp);
    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "y", &arr);   /* params: none for plain */
    dbus_message_iter_close_container(&st, &arr);
    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "y", &arr);
    const unsigned char *sb = (const unsigned char *) secret;
    dbus_message_iter_append_fixed_array(&arr, DBUS_TYPE_BYTE, &sb, (int) strlen(secret));
    dbus_message_iter_close_container(&st, &arr);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &type);
    dbus_message_iter_close_container(&it, &st);
    dbus_bool_t replace = TRUE;
    dbus_message_iter_append_basic(&it, DBUS_TYPE_BOOLEAN, &replace);
    DBusMessage *r = dbus_connection_send_with_reply_and_block(c, m, 5000, NULL);
    dbus_message_unref(m);
    int ok = 0;
    if (r) {
        const char *item = NULL, *prompt = NULL;
        ok = dbus_message_get_args(r, NULL, DBUS_TYPE_OBJECT_PATH, &item, DBUS_TYPE_OBJECT_PATH, &prompt,
                                   DBUS_TYPE_INVALID) && item && strcmp(item, "/") && (!prompt || !strcmp(prompt, "/"));
        dbus_message_unref(r);
    }
    close_session(c, sess);
    return ok;
}

int sx_secret_clear(const char *const *attrs)
{
    DBusConnection *c = bus();
    char sess[256], items[16][256];
    if (!c || !open_session(c, sess, sizeof sess))
        return 0;
    int n = search(c, attrs, items, 16), gone = 0;
    for (int i = 0; i < n; i++) {
        DBusMessage *m = dbus_message_new_method_call(SS_DEST, items[i], "org.freedesktop.Secret.Item", "Delete");
        DBusMessage *r = dbus_connection_send_with_reply_and_block(c, m, 5000, NULL);
        dbus_message_unref(m);
        if (r) {
            gone++;
            dbus_message_unref(r);
        }
    }
    close_session(c, sess);
    return gone;
}
