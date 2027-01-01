/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the parts of the service share
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winsvc.h>
#include <winsock2.h>
#include <ws2ipdef.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <ras.h>
#include <raserror.h>
#include <reactos/pawvpn.h>

/* LINKS **********************************************************************/

typedef struct _LINK LINK, *PLINK;

struct _LINK
{
    BOOL Used;
    HANDLE Thread;
    HANDLE Stop;                /* somebody wants it to end */
    WCHAR Owner[128];           /* SID of the one who dialled */
    PAWVPN_LINK Info;           /* under LinkLock */
    BYTE *Secret;
    DWORD SecretSize;
};

extern CRITICAL_SECTION LinkLock;

void LinkState(PLINK Link, DWORD State);
void LinkUp(PLINK Link, DWORD Address, DWORD ServerAddress);
void Say(PCWSTR Format, ...);   /* to the debugger, never with secrets */

/* Each of them runs until Link->Stop, and returns why it ended */
DWORD WireGuardRun(PLINK Link);
DWORD SstpRun(PLINK Link);
/* Automatic: give up soon if nobody answers, there is something else to try */
DWORD Ikev2Run(PLINK Link, BOOL Automatic);
void WireGuardShow(PSTR Text, PCSTR Secret);

/* THE NETWORK CARD (tun.c) ***************************************************/

typedef struct _TUN TUN, *PTUN;

typedef struct _TUN_NET
{
    DWORD Address, Mask;        /* in the order of the network */
    DWORD Mtu;
    DWORD Dns[4];
    DWORD DnsCount;
} TUN_NET, *PTUN_NET;

/* Makes the card and brings it up with that address. Id is what it should be known by, and then is */
DWORD TunOpen(PTUN *Tun, PCWSTR Name, GUID *Id, const TUN_NET *Net);
void TunClose(PTUN Tun);
HANDLE TunEvent(PTUN Tun);      /* set when packets wait */
const BYTE *TunRead(PTUN Tun, DWORD *Size);
void TunReadDone(PTUN Tun, const BYTE *Packet);
void TunWrite(PTUN Tun, const void *Packet, DWORD Size);
DWORD TunRoute(PTUN Tun, DWORD Address, DWORD Mask);
/* After the routes: from now on PawOS asks the name servers from TUN_NET */
void TunReady(PTUN Tun);
/* Keeps the way to the server out of the tunnel. To be called again now and then */
void TunKeepServer(PTUN Tun, DWORD Server);
/* Forgets what a crash may have left */
void TunCleanUp(void);
/* What an address belonged to before there were masks. Windows does it the same way */
DWORD TunOldMask(DWORD Address);

/* CERTIFICATES (cert.c) ******************************************************/

/* Is it the server that it says it is? The ones in between are looked for in the store that Cert is in */
DWORD CertIsServer(const struct _CERT_CONTEXT *Cert, PCSTR Host);

/* SECRETS (secret.c) *********************************************************/

DWORD SecretKeep(PCWSTR Owner, PCWSTR Entry, const BYTE *Data, DWORD Size);
/* To be freed with SecretFree */
DWORD SecretGet(PCWSTR Owner, PCWSTR Entry, BYTE **Data, DWORD *Size);
DWORD SecretRename(PCWSTR Owner, PCWSTR Entry, PCWSTR NewEntry);
void SecretFree(BYTE *Data, DWORD Size);
void Wipe(void *Data, SIZE_T Size);
