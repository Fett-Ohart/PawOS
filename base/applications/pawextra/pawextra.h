/*
 * PROJECT:     PawOS Optional Extras
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the parts of the program know of each other
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#pragma once

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <wingdi.h>
#include <winuser.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <strsafe.h>
#include <stdlib.h>
#include <reactos/pawui.h>
#include "resource.h"

typedef enum { PART_PICTURES, PART_VIDEO, PART_WIFI, PART_COUNT } PART;

/* One file. The texts point into the list, which stays in memory. */
typedef struct
{
    PART Part;
    BOOL Needed;            /* Wi-Fi: this PC has a chip that asks for it. Others: always */
    BOOL Here;              /* set by List_Look() */
    ULONG Size;
    PCSTR Sha;              /* of the file itself, 64 hex digits */
    PCSTR Target;           /* below the folder of its part */
    PCSTR Member;           /* its name inside the package. "-": the download is the file. "*": one packed file */
    ULONG PackSize;
    PCSTR PackSha;
    PCSTR Licence;
    PCSTR Url;
} EXTRA;

extern EXTRA *g_Extras;
extern UINT g_ExtraCount;

/* list.c */
BOOL List_Load(VOID);
VOID List_Look(VOID);                                   /* what is here already? Reads the files, so not for the window's thread */
BOOL List_Path(const EXTRA *Extra, PWSTR Path);         /* where it belongs, MAX_PATH */
UINT List_Missing(VOID);
BOOL Sha_Is(const BYTE *Data, SIZE_T Size, PCSTR Sha);
BYTE *File_Read(PCWSTR Path, ULONG Size);               /* NULL unless it is exactly that long */
BOOL Wanted_Get(VOID);
BOOL Wanted_Set(BOOL On);

/* fetch.c */
typedef enum { GOT_ALL, GOT_NOTHING, GOT_OFFLINE, GOT_BROKEN, GOT_NO_ROOM, GOT_STOPPED } GOT;
typedef VOID (*FETCH_STEP)(PVOID Context, UINT Number, UINT Count);

typedef struct
{
    PCWSTR Folder;          /* only from here. NULL: from the sticks and discs in this PC, then from the internet */
    BOOL Offline;           /* leave the internet out */
    BOOL OnlyWifi;
    FETCH_STEP Step;
    PVOID Context;
    volatile LONG *Stop;
    BOOL NewWifi;           /* out: it takes a restart */
    UINT Taken;             /* out */
} FETCH;

GOT Fetch_Run(FETCH *Fetch);
VOID Fetch_Remove(VOID);                                /* pictures and videos. Wi-Fi stays, or the PC could be cut off */

/* window.c */
INT Window_Run(HINSTANCE Instance, INT Show, BOOL Start, BOOL OnlyAbout);
