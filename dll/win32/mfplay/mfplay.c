/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Media Foundation's old player, which PawOS doesn't have
 * COPYRIGHT:   Copyright 2026 The PawOS project
 */

#include <windef.h>
#include <winbase.h>
#include <winerror.h>

/* LibreOffice needs this file to start, and shows no video when it gets no player */
HRESULT WINAPI MFPCreateMediaPlayer(PCWSTR Url, BOOL Start, DWORD Options, PVOID Callback, HWND Window, PVOID *Player)
{
    if (Player)
        *Player = NULL;
    return E_NOTIMPL;
}
