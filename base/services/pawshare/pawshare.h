/*
 * PROJECT:     PawOS sharing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The service that shares folders with the home network
 */
#ifndef _PAWSHARE_H_
#define _PAWSHARE_H_

#define WIN32_NO_STATUS
#include <windows.h>
#include <winsock2.h>
#undef WIN32_NO_STATUS
#define NTOS_MODE_USER
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <ntstatus.h>
#include <stdlib.h>
#include <string.h>
#include "server.h"
#include "settings.h"

ULONG __cdecl DbgPrint(PCCH Format, ...);

/* files.c; share is a const SHARE */
nts FileOpen(void *me, void *share, const uint16_t *path, unsigned length,
             uint32_t access, uint32_t attributes, uint32_t sharing,
             uint32_t disposition, uint32_t options, void **file,
             uint32_t *action);
void FileClose(void *me, void *file);
nts FileInfo(void *me, void *file, ps_info *info);
nts FileRead(void *me, void *file, uint64_t at, void *to, uint32_t *size);
nts FileWrite(void *me, void *file, uint64_t at, const void *from,
              uint32_t *size);
nts FileFlush(void *me, void *file);
nts FileSetSize(void *me, void *file, uint64_t size);
nts FileSetBasic(void *me, void *file, const ps_info *info);
nts FileSetDelete(void *me, void *file, int yes);
nts FileRename(void *me, void *file, void *share, const uint16_t *path,
               unsigned length, int replace);
nts FileLock(void *me, void *file, uint64_t at, uint64_t size, int exclusive,
             int unlock);
nts FileList(void *me, void *file, int restart, ps_entry *entry);
nts FileSpace(void *me, void *share, uint64_t *total, uint64_t *space);

#endif
