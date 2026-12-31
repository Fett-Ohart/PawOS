/*
 * PROJECT:     PawOS archive helper
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     What "unpack.exe /list" writes to its output, read by zipfldr.dll
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#define UNPACK_LIST_MAGIC   0x31574150 /* "PAW1" */
#define UNPACK_LIST_MAX     200000     /* The folder view gives up long before this */
#define UNPACK_NAME_MAX     1024

#define UNPACK_ITEM_FOLDER  1
#define UNPACK_ITEM_LOCKED  2

/* The output is UNPACK_LIST_MAGIC, then these, each followed by its name (not zero ended) */
#include <pshpack1.h>
typedef struct _UNPACK_ITEM
{
    ULONG64 Size;
    DWORD DosDate;
    WORD Flags;
    WORD NameLength; /* In characters */
} UNPACK_ITEM;
#include <poppack.h>
