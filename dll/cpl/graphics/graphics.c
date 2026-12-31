/*
 * PROJECT:     PawOS Control Panel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Graphics button. It opens Overpaw, which steps aside for the maker's own app if the person wants that
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <shellapi.h>
#include <cpl.h>

#include "resource.h"

static HINSTANCE Inst;

LONG CALLBACK CPlApplet(HWND hwnd, UINT msg, LPARAM lp1, LPARAM lp2)
{
    WCHAR text[128], name[64];
    CPLINFO *info;

    switch (msg)
    {
        case CPL_INIT:
        case CPL_GETCOUNT:
            return 1;
        case CPL_INQUIRE:
            info = (CPLINFO *)lp2;
            info->idIcon = IDI_GRAPHICS;
            info->idName = IDS_NAME;
            info->idInfo = IDS_INFO;
            info->lData = 0;
            return 0;
        case CPL_DBLCLK:
            if ((INT_PTR)ShellExecuteW(hwnd, NULL, L"overpaw.exe", L"/graphics", NULL, SW_SHOWNORMAL) <= 32)
            {
                LoadStringW(Inst, IDS_FAILED, text, ARRAYSIZE(text));
                LoadStringW(Inst, IDS_NAME, name, ARRAYSIZE(name));
                MessageBoxW(hwnd, text, name, MB_ICONWARNING);
            }
            return 0;
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD why, LPVOID reserved)
{
    if (why == DLL_PROCESS_ATTACH)
    {
        Inst = inst;
        DisableThreadLibraryCalls(inst);
    }
    return TRUE;
}
