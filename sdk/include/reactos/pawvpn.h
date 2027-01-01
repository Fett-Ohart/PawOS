/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What rasapi32 and the VPN service say to each other
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * One PAWVPN_REQUEST goes through the pipe, one PAWVPN_ANSWER comes back. The
 * service knows who asks from the pipe itself.
 */

#pragma once

#define PAWVPN_SERVICE      L"RasMan"
#define PAWVPN_PIPE         L"\\\\.\\pipe\\pawvpn"

#define PAWVPN_MAX_NAME     256
#define PAWVPN_MAX_SECRET   16384
#define PAWVPN_MAX_LINKS    8

/* Commands */
#define PAWVPN_DIAL         1   /* Entry, Phonebook, Kind, Server, User..., answer: Id */
#define PAWVPN_HANGUP       2   /* Id */
#define PAWVPN_LIST         3   /* answer: Links */
#define PAWVPN_KEEP         4   /* Entry, Secret: store it. Empty: forget it */
#define PAWVPN_RENAME       5   /* Entry, Server = the new name */
#define PAWVPN_SHOW         6   /* Entry, answer: Text = the secret without its keys and passwords */

/* Kinds of connection */
#define PAWVPN_WIREGUARD    1   /* the secret is a WireGuard file, UTF-8 */
#define PAWVPN_SSTP         2   /* the secret is a PAWVPN_LOGIN */
#define PAWVPN_IKEV2        3   /* the same */
#define PAWVPN_AUTOMATIC    4   /* the same, IKEv2 or else SSTP. Once it dials, the link says which */

/* Flags */
#define PAWVPN_EVERYONE     1   /* the entry is in the phonebook for all users */
#define PAWVPN_ONLY_THERE   2   /* only what belongs to the other network goes through */

/* What can go wrong and has no number in raserror.h. 868 is the one that Windows uses */
#define PAWVPN_ERROR_NAME       868     /* no address for the server's name */
#define PAWVPN_ERROR_NO_VPN     895     /* somebody answers, but not a VPN server */
#define PAWVPN_ERROR_LOGIN_KIND 896     /* wants something other than a name and a password */
#define PAWVPN_ERROR_NO_COMMON  897     /* no encryption that both sides know */

typedef struct _PAWVPN_LOGIN
{
    WCHAR User[PAWVPN_MAX_NAME + 1];
    WCHAR Domain[PAWVPN_MAX_NAME + 1];
    WCHAR Password[PAWVPN_MAX_NAME + 1];
} PAWVPN_LOGIN, *PPAWVPN_LOGIN;

typedef struct _PAWVPN_REQUEST
{
    DWORD Size;
    DWORD Command;
    DWORD Kind;
    DWORD Flags;
    DWORD Id;
    WCHAR Entry[PAWVPN_MAX_NAME + 1];
    WCHAR Phonebook[MAX_PATH + 1];
    WCHAR Server[PAWVPN_MAX_NAME + 1];
    DWORD SecretSize;           /* for PAWVPN_DIAL: 0 = use the one that was kept */
    BYTE Secret[PAWVPN_MAX_SECRET];
} PAWVPN_REQUEST, *PPAWVPN_REQUEST;

typedef struct _PAWVPN_LINK
{
    DWORD Id;
    DWORD Kind;
    DWORD Flags;
    DWORD State;                /* RASCS_... */
    DWORD Error;                /* a RAS or system error, when State is RASCS_Disconnected */
    DWORD Seconds;              /* since it is connected */
    DWORD SinceContact;         /* seconds since the other side was heard, ~0 = never */
    DWORD Address;              /* of this PC in the other network */
    DWORD ServerAddress;
    DWORD Mine;                 /* the one who asks has dialled it */
    ULONGLONG BytesIn, BytesOut;
    ULONGLONG PacketsIn, PacketsOut;
    GUID Adapter;
    WCHAR Entry[PAWVPN_MAX_NAME + 1];
    WCHAR Phonebook[MAX_PATH + 1];
    WCHAR Server[PAWVPN_MAX_NAME + 1];
} PAWVPN_LINK, *PPAWVPN_LINK;

typedef struct _PAWVPN_ANSWER
{
    DWORD Size;
    DWORD Error;
    DWORD Id;
    DWORD Count;
    union
    {
        PAWVPN_LINK Links[PAWVPN_MAX_LINKS];
        CHAR Text[PAWVPN_MAX_SECRET];
    };
} PAWVPN_ANSWER, *PPAWVPN_ANSWER;
