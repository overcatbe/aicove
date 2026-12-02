/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A persona's own window: everything about it, saved into its folder as plain text (editor.c) */
#ifndef AICOVESX_EDITOR_H
#define AICOVESX_EDITOR_H
#include "slynx.h"

/* opens the persona's window (already open: to the front); saved(old_id, id) after every Save
 * (a new name renames its folder: id is then the new one) */
void editor_open(const char *id, void (*saved)(const char *old_id, const char *id));
void editor_close(const char *id);              /* its window goes, unsaved changes too */
int editor_is_open(const char *id);

#endif
