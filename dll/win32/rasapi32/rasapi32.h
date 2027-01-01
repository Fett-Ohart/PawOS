/*
 * PROJECT:     PawOS Remote Access
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Shared by the files of rasapi32
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <winreg.h>
#include <winsvc.h>
#include <winuser.h>
#include <objbase.h>
#include <shlobj.h>
#include <ras.h>
#include <raserror.h>
#include <reactos/pawras.h>
#include <wine/debug.h>

/* client.c: the way to the service */

/* Start: start it if it isn't running. Without, an absent service answers ERROR_SERVICE_NOT_ACTIVE */
DWORD AskService(PPAWVPN_REQUEST Request, PPAWVPN_ANSWER Answer, BOOL Start);
/* All connections, to be freed with free(). Doesn't start the service */
DWORD GetLinks(PPAWVPN_LINK *Links, DWORD *Count);
DWORD GetLink(HRASCONN Connection, PPAWVPN_LINK Link);
DWORD KeepSecret(LPCWSTR Entry, BOOL Everyone, const void *Data, DWORD Size);
DWORD HangUp(HRASCONN Connection);

/* phonebook.c */

typedef struct _ENTRY
{
    WCHAR Name[RAS_MaxEntryName + 1];
    WCHAR Phonebook[MAX_PATH];
    BOOL Everyone;              /* in the phonebook for all users */
} ENTRY, *PENTRY;

/* Finds an entry; Phonebook may be NULL for the usual ones */
DWORD FindEntry(LPCWSTR Phonebook, LPCWSTR Name, PENTRY Entry);
/* Where a new one belongs */
DWORD NewEntry(LPCWSTR Phonebook, LPCWSTR Name, PENTRY Entry);
/* Every entry, to be freed with free() */
DWORD ListEntries(LPCWSTR Phonebook, PENTRY *Entries, DWORD *Count);
DWORD CheckName(LPCWSTR Name);
DWORD ReadEntry(const ENTRY *Entry, RASENTRYW *Data);
DWORD WriteEntry(const ENTRY *Entry, const RASENTRYW *Data);
DWORD GetNumber(const ENTRY *Entry, LPCWSTR Key, DWORD Default);
BOOL SetNumber(const ENTRY *Entry, LPCWSTR Key, DWORD Value);
void GetText(const ENTRY *Entry, LPCWSTR Key, LPWSTR Text, DWORD Size);
BOOL SetText(const ENTRY *Entry, LPCWSTR Key, LPCWSTR Text);
DWORD RemoveEntry(const ENTRY *Entry);
DWORD RenameEntry(const ENTRY *Entry, LPCWSTR NewName);
DWORD EntryKind(const ENTRY *Entry);

#define DEVICE_WIREGUARD    L"WireGuard"
#define DEVICE_SSTP         L"WAN Miniport (SSTP)"
#define DEVICE_IKEV2        L"WAN Miniport (IKEv2)"

#ifndef VS_SstpOnly
#define VS_SstpOnly         5
#define VS_SstpFirst        6
#define VS_Ikev2Only        7
#define VS_Ikev2First       8
#endif

/* errors.c */
LPCWSTR ErrorText(DWORD Error);
