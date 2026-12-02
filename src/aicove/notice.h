/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 overcatbe */
/* A desktop notice (a slynxnote bubble), also from cron (notice.c) */
#ifndef AICOVESX_NOTICE_H
#define AICOVESX_NOTICE_H

int notice_send(const char *summary, const char *body);    /* 0: no desktop to tell */
/* the same; a click on it opens the chat open (persona/chat.txt) in AIcove, waited for while it shows */
int notice_send_open(const char *summary, const char *body, const char *open);

#endif
