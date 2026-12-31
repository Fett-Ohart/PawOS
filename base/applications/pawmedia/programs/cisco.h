/*
 * PROJECT:     PawOS Player
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Fetches Cisco's OpenH264 library, checks it and loads it
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#define WM_CISCO_PROGRESS   (WM_APP + 10)   /* wParam: percent */
#define WM_CISCO_DONE       (WM_APP + 11)   /* wParam: a CiscoResult */

enum CiscoResult { CISCO_OK, CISCO_NO_INTERNET, CISCO_WRONG_FILE, CISCO_NO_ROOM };

BOOL Cisco_IsHere();            /* fetched and unchanged, switched on or not */
BOOL Cisco_IsOn();
void Cisco_SetOn(BOOL on);
HMODULE Cisco_Load();           /* NULL if it isn't there, was changed or is switched off */
BOOL Cisco_Fetch(HWND hwnd);    /* works in the background and tells the window */
