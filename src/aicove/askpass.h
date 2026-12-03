/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* aicove --askpass PROMPT: ssh's password question in a window of AIcove's (askpass.c) */
#ifndef AICOVE_ASKPASS_H
#define AICOVE_ASKPASS_H

int askpass_main(int argc, char **argv);    /* main() with --askpass: the answer on stdout, 1 cancelled */

#endif
