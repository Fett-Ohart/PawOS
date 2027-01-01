/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     The networks whose password is remembered
 */
#pragma once

typedef struct _WIFI_KNOWN
{
    ULONG Length;
    UCHAR Name[32];
    CHAR Password[64];          /* empty: an open network */
    LARGE_INTEGER Used;         /* when it was joined last */
} WIFI_KNOWN;

/* All at PASSIVE_LEVEL */
ULONG WifiKnownRead(WIFI_KNOWN *List, ULONG Most);      /* returns how many there are in List */
void WifiKnownSave(const WIFI_KNOWN *Network);          /* Used is filled in here */
void WifiKnownForget(const UCHAR *Name, ULONG Length);
