/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Tools: the window that makes a tool or changes one (tooldlg.c). */
#ifndef SYS_TOOLDLG_H
#define SYS_TOOLDLG_H

#include "tools.h"

/* t NULL: a new one; else that tool to change (or delete). all/n: every tool (their categories).
 * done: something was saved or deleted (the page reads the tools again) */
void tool_window_open(const Tool *t, const Tool *all, int n, void (*done)(void));

#endif
