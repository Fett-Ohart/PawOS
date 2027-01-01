/*
 * PROJECT:     PawOS network files service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the parts of the service share
 */
#pragma once

#define WIN32_NO_STATUS
#include <winsock2.h>
#include <windows.h>
#include <winioctl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "smbfs.h"

/* work.c: does what the driver asks for */
BOOL WorkStart(VOID);
VOID WorkStop(VOID);

/* logins.c: names and passwords */
VOID LoginsInit(VOID);
VOID LoginsGet(uint64_t owner, const char *server, smbfs_login *login);
VOID LoginsSet(uint64_t owner, PCWSTR sid, const char *server,
               const smbfs_login *login, BOOL remember);
VOID LoginsForget(uint64_t owner, PCWSTR sid, const char *server);

/* pipe.c: answers programs */
BOOL PipeStart(VOID);
VOID PipeStop(VOID);

#define ToUtf8(from, to, size) \
    WideCharToMultiByte(CP_UTF8, 0, from, -1, to, size, NULL, NULL)
#define ToWide(from, to, count) \
    MultiByteToWideChar(CP_UTF8, 0, from, -1, to, count)
