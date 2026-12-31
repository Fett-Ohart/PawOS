/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads the names on every drive and keeps up with what changes
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include "names.h"

#define MAX_FOUND   100

struct CFound
{
    WCHAR Path[MAX_PATH * 2];
    INT Score;
    WORD Flags;
};

void Drives_Init(HWND hwndNotify, UINT message);    /* the message comes when a drive has been read */
void Drives_Refresh();                              /* look for new drives, and read again what can't be watched */
INT Drives_Search(LPCWSTR text, CFound *found, INT max, DWORD *total);
DWORD Drives_Count(BOOL *reading);
