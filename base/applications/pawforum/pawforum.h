/*
 * PROJECT:     PawOS Community
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the window and the line to the forum share
 * COPYRIGHT:   Copyright 2027 Rune Paw
 */

#pragma once

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <winreg.h>
#include <wingdi.h>
#include <winuser.h>
#include <strsafe.h>
#include "core/json.h"
#include "core/words.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The one place with the address. An administrator can name another one: HKLM\SOFTWARE\PawOS\Forum, "Address" */
#define FORUM_ADDRESS   L"https://forum.runepaw.games"

enum { NET_OFFLINE = 0, NET_CLOSED = 1 };       /* instead of a status, which starts at 100 */

typedef struct
{
    INT Status;
    JS *Answer;                     /* NULL if it wasn't JSON */
} NET_ANSWER;

/* Blocks: only for a thread of its own. Path starts with "/". Body and token may be NULL. */
void Net_Ask(const char *verb, const char *path, const char *body, const char *token, NET_ANSWER *answer);
/* The same for somebody without an account who wants one: the forum wants to see its front door used first */
void Net_Join(const char *body, NET_ANSWER *answer);

#ifdef __cplusplus
}
#endif
