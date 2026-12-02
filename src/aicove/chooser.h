/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* AIcove's own file chooser (chooser.c): aicove --choose file|folder|save START [NAME] */
#ifndef AICOVE_CHOOSER_H
#define AICOVE_CHOOSER_H

int chooser_main(int argc, char **argv);    /* main() with --choose: the path on stdout, 1 cancelled */
const char *chooser_self(void);             /* AIcove's own program, to run as the chooser */

#endif
