/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* Never write: words no persona may use, for all of them (never.c) */
#ifndef AICOVESX_NEVER_H
#define AICOVESX_NEVER_H
#include "slynx.h"

/* the words blocked for the model that runs (llama-server's id), into a request as logit_bias */
void never_to(SxJson *req, const char *model);
/* the window: the list to edit, and which words this model can't block */
void never_window(const char *model);

#endif
