/*
 * PROJECT:     PawOS Shield
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How a driver asks the Shield to make its code unchangeable until the next start
 */

#pragma once

/* A callback object that the Shield makes. ExNotifyCallback(it, any address inside the driver, PAWSEAL_...).
   The Shield looks up which driver that is, and seals its code, its constants and its list of imported functions.
   If it isn't up yet, it does so once it is. Without a Shield nothing happens.
   Only for drivers that never unload: the memory stays sealed. */
#define PAWSEAL_CALLBACK_NAME L"\\Callback\\PawShield"

#define PAWSEAL_ME          0
#define PAWSEAL_ME_AND_GATES 1  /* and the section below in the kernel: who gets asked before programs start and files change */

/* Variables of the kernel that are set once per start. A section gets memory pages of its own. */
#define PAWSEAL_SECTION "PAWSEAL"
