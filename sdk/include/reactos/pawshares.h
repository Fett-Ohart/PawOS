/*
 * PROJECT:     PawOS network files service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How programs talk to the service that knows other computers
 *
 * One question and one answer per call, with CallNamedPipeW. The service looks
 * who is asking, so everybody only gets at their own logins.
 */
#pragma once

#define PAWSHARES_PIPE      L"\\\\.\\pipe\\pawshares"
#define PAWSHARES_SERVICE   L"smb2d"
#define PAWSHARES_WAIT      20000       /* ms */
#define PAWSHARES_MAX       64          /* names in one answer */

enum {
    PAW_ASK_CONNECT = 1,    /* Server, Share; User and Password if known */
    PAW_ASK_SERVERS,        /* who shares files on this network? */
    PAW_ASK_SHARES,         /* Server: what does it share? */
    PAW_ASK_DISCONNECT,     /* Server, Share */
    PAW_ASK_FORGET,         /* Server: forget its password */
    PAW_ASK_USER            /* Server: whose name do we use there? */
};

#define PAW_REMEMBER        1   /* CONNECT: keep the password */
#define PAW_FORCE           2   /* DISCONNECT: even if files are open */
#define PAW_LOGIN           4   /* CONNECT: User and Password count */

typedef struct {
    DWORD Ask;
    DWORD Flags;
    WCHAR Server[256];
    WCHAR Share[256];
    WCHAR User[256];            /* also computer\name */
    WCHAR Password[256];
} PAWSHARES_ASK;

typedef struct {
    WCHAR Name[256];
    WCHAR About[128];
} PAWSHARES_NAME;

typedef struct {
    DWORD Error;                /* a Win32 error, 0 = fine */
    DWORD Version;              /* CONNECT: of SMB, such as 0x0311 */
    BOOL Encrypted;
    BOOL Guest;
    DWORD Count;                /* names that follow */
    PAWSHARES_NAME Names[ANYSIZE_ARRAY];
} PAWSHARES_ANSWER;
