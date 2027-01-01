/*
 * PROJECT:     Let Claude keep testing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window for signing in
 * COPYRIGHT:   Copyright 2027 Rune Paw
 */

#pragma once

/* Claude: the path of claude.exe. Place: the folder that it works in. Shows the window that is there already, if any. */
VOID SignIn_Open(HWND hOwner, PCWSTR Claude, PCWSTR Place);

/* For the message loop: TRUE if the message was for a field or a button of the window */
BOOL SignIn_Message(MSG *Msg);

/* Claude Code thinks that this program is the browser. TRUE if this start was only for handing the address over. */
BOOL SignIn_TakeAddress(PCWSTR CommandLine);
VOID SignIn_Close(VOID);
