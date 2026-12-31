/*
 * PROJECT:     PawOS sharing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What is shared, with whom and where; the window and the service
 */
#ifndef _PAWSHARE_SETTINGS_H_
#define _PAWSHARE_SETTINGS_H_

#define PAWSHARE_SERVICE    L"pawshare"
#define PAWSHARE_RELOAD     128             /* a service control */
#define PAWSHARE_MAX        32              /* shared folders */

typedef struct _SHARE {
    WCHAR name[81], remark[81];
    WCHAR path[MAX_PATH];
    BOOL readonly;
} SHARE;

typedef struct _NETWORK {
    ULONG address, netmask, router;         /* network byte order */
    WCHAR key[40];      /* the router's own number, or the addresses */
    WCHAR card[132];
    DWORD home;         /* 0 not asked yet, 1 home, 2 not home */
} NETWORK;

/* The next ones need an administrator, reading doesn't */
DWORD SharesRead(SHARE *all, DWORD max);
LONG ShareAdd(const SHARE *share);
LONG ShareRemove(PCWSTR name);
/* The name and password that others type in. The password isn't kept, only its
 * NT hash, and only the system can read that. */
void PersonRead(WCHAR user[64]);
LONG PersonWrite(PCWSTR user, PCWSTR password);
LONG PersonRename(PCWSTR user);
BOOL PersonHash(BYTE hash[16]);             /* the service only */

DWORD NetworksRead(NETWORK *all, DWORD max);
LONG NetworkSetHome(PCWSTR key, DWORD home);

/* After any change: starts, stops or tells the service */
LONG SharingApply(void);

#endif
