/*
 * PROJECT:     PawOS Remote Access
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What rasapi32 can do beyond Windows' functions, for PawOS's own windows
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include <ras.h>
#include <reactos/pawvpn.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Makes or replaces an entry from the text of a WireGuard file. The file itself goes to the
   service, which gives its keys to nobody. */
DWORD WINAPI PawRasSetWireGuard(LPCWSTR Phonebook, LPCWSTR Entry, LPCSTR File, DWORD Size);

/* PAWVPN_WIREGUARD, PAWVPN_SSTP... or 0 for something PawOS can't dial */
DWORD WINAPI PawRasGetKind(LPCWSTR Phonebook, LPCWSTR Entry);

/* The WireGuard file without its keys */
DWORD WINAPI PawRasShow(LPCWSTR Phonebook, LPCWSTR Entry, LPSTR Text, DWORD Size);

/* Everything the service knows about a connection */
DWORD WINAPI PawRasGetLink(HRASCONN Connection, PPAWVPN_LINK Link);

#ifdef __cplusplus
}
#endif
