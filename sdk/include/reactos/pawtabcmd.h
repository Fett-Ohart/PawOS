/*
 * PROJECT:     PawOS folder tabs
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How shell32 asks a folder window (browseui) for a tab
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

/* A command group of the folder window's IOleCommandTarget. A window without tabs answers QueryStatus with cmdf 0. */
static const GUID CGID_PawTabs = { 0x6d2f0a51, 0x3c1e, 0x4b7a, { 0x9d, 0x54, 0x50, 0x61, 0x77, 0x54, 0x61, 0x62 } };

#define PAWTAB_OPEN     1   /* opens a folder in a tab behind the others. pvaIn: VT_BYREF, byref is the absolute PIDL */

/***** for other programs, such as the kit's packs: messages to a folder window *****/

#define PAWTAB_WINDOW_CLASS L"CabinetWClass"

/* WM_COPYDATA, wParam is your window, no data. Before it returns, your window gets a PAWTAB_LIST */
#define PAWTAB_ASK      0x41544150

/* WM_COPYDATA. The data is a DWORD with the number of the tab in front, and then the folders as wide letters, each with a
 * zero at its end, and one more zero. Sent to a folder window, it opens the second folder and the later ones in tabs behind
 * the first, which has to be the folder that is open there already, and shows that tab. */
#define PAWTAB_LIST     0x4C544150
