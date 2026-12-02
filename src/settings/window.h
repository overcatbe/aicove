/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* AIcove's Settings window (window.c) */
#ifndef SETTINGS_WINDOW_H
#define SETTINGS_WINDOW_H

/* open it (or bring it to the front) on a tab: "models", "pictures", "voice", "search", "look";
 * "ai/models" (slynx's page names) too; NULL: the first */
void settings_open(const char *id);

#endif
