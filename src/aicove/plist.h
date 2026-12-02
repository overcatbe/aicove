/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* The persona list: round portraits and names (plist.c) */
#ifndef AICOVESX_PLIST_H
#define AICOVESX_PLIST_H
#include "slynx.h"

SxWidget *plist_new(SxWindow *win);
/* pictures[i]: the persona's picture file, "" or NULL: its first letter */
void plist_set_items(SxWidget *w, const char *const *names, const char *const *pictures, int n, int selected);
int plist_get(SxWidget *w);                     /* the chosen row, -1 none */
void plist_set(SxWidget *w, int selected);
void plist_on_action(SxWidget *w, void (*cb)(SxWidget *w, int row, int action, void *data), void *data);  /* ✎ */
/* dragged from one row to another's place */
void plist_on_move(SxWidget *w, void (*cb)(SxWidget *w, int from, int to, void *data), void *data);
void plist_on_menu(SxWidget *w, void (*cb)(SxWidget *w, int row, void *data), void *data);  /* right-click */

#endif
