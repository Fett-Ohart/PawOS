/*
 * PROJECT:     PawOS shell32
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Space in a folder shows what is in the file, in a window of its own (base/applications/pawkit/peek.cpp)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include <reactos/pawkit.h>
#include "PawPeek.h"

#define TYPING_MS 500   /* the list forgets the letters after about as long */

static BOOL IsWanted()
{
    return SHRegGetBoolUSValueW(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", L"PawPeek", FALSE, TRUE);
}

/* The peek window, if it is showing something for this folder */
static HWND FindPeek(HWND hwndOwner)
{
    DWORD_PTR owner = 0;
    HWND hwnd = FindWindowW(PAWPEEK_CLASS, NULL);
    if (!hwnd || !IsWindowVisible(hwnd) ||
        !SendMessageTimeoutW(hwnd, PAWPEEK_OWNER, 0, 0, SMTO_ABORTIFHUNG, 200, &owner) || (HWND)owner != hwndOwner)
    {
        return NULL;
    }
    return hwnd;
}

static BOOL GetFilePath(LPCITEMIDLIST pidlFolder, PCUITEMID_CHILD pidl, LPWSTR path)
{
    CComHeapPtr<ITEMIDLIST> pidlFull(ILCombine(pidlFolder, pidl));
    return pidlFull && SHGetPathFromIDListW(pidlFull, path) && path[0];
}

static BOOL Show(HWND hwndOwner, LPCWSTR path)
{
    HWND hwnd = FindWindowW(PAWPEEK_CLASS, NULL);
    if (hwnd)
    {
        COPYDATASTRUCT data = { PAWPEEK_SHOW, (DWORD)((wcslen(path) + 1) * sizeof(WCHAR)), const_cast<LPWSTR>(path) };
        DWORD_PTR result = 0;
        return SendMessageTimeoutW(hwnd, WM_COPYDATA, (WPARAM)hwndOwner, (LPARAM)&data, SMTO_ABORTIFHUNG, 1000, &result) && result;
    }

    WCHAR exe[MAX_PATH], cmdLine[MAX_PATH * 2 + 64];
    GetSystemDirectoryW(exe, _countof(exe));
    PathAppendW(exe, PAWPEEK_EXE);
    StringCchPrintfW(cmdLine, _countof(cmdLine), L"\"%s\" %lx %s", exe, (ULONG)(ULONG_PTR)hwndOwner, path);
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        return FALSE;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return TRUE;
}

/* Returns TRUE when the key was for peeking */
BOOL PawPeek_Key(CPawPeek *peek, HWND hwndOwner, LPCITEMIDLIST pidlFolder, PCUITEMID_CHILD pidl, const MSG *msg)
{
    if (msg->message != WM_KEYDOWN)
        return FALSE;

    BOOL plain = GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_SHIFT) >= 0 && GetKeyState(VK_MENU) >= 0;
    if (msg->wParam != VK_SPACE)
    {
        /* while a name is being typed, Space belongs to the name */
        if ((msg->wParam >= '0' && msg->wParam <= '9') || (msg->wParam >= 'A' && msg->wParam <= 'Z') ||
            (msg->wParam >= VK_OEM_1 && msg->wParam <= VK_OEM_102))
        {
            peek->Typing = plain || GetKeyState(VK_SHIFT) < 0;
            peek->TypedAt = msg->time;
        }
        if (!peek->Open || !plain || (msg->wParam != VK_ESCAPE && msg->wParam != VK_PRIOR && msg->wParam != VK_NEXT))
            return FALSE;
        HWND hwnd = FindPeek(hwndOwner);
        if (!hwnd)
        {
            peek->Open = FALSE;
            return FALSE;
        }
        if (msg->wParam == VK_ESCAPE)
        {
            PostMessageW(hwnd, PAWPEEK_HIDE, 0, 0);
            peek->Open = FALSE;
        }
        else
        {
            PostMessageW(hwnd, PAWPEEK_SCROLL, msg->wParam == VK_NEXT ? 1 : -1, 0);
        }
        return TRUE;
    }

    if (peek->Typing && msg->time - peek->TypedAt < TYPING_MS)
    {
        peek->TypedAt = msg->time;
        return FALSE;
    }
    peek->Typing = FALSE;
    if (!plain)
        return FALSE;
    if (msg->lParam & (1 << 30))
        return peek->Open;      /* the key is being held down */

    HWND hwnd = peek->Open ? FindPeek(hwndOwner) : NULL;
    if (hwnd)
    {
        PostMessageW(hwnd, PAWPEEK_HIDE, 0, 0);
        peek->Open = FALSE;
        return TRUE;
    }
    WCHAR path[MAX_PATH];
    if (!pidl || !IsWanted() || !GetFilePath(pidlFolder, pidl, path))
        return FALSE;
    peek->Open = Show(hwndOwner, path);
    return peek->Open;
}

/* Another file was selected */
void PawPeek_Selected(CPawPeek *peek, HWND hwndOwner, LPCITEMIDLIST pidlFolder, PCUITEMID_CHILD pidl)
{
    WCHAR path[MAX_PATH];
    if (!peek->Open)
        return;
    if (!FindPeek(hwndOwner))
        peek->Open = FALSE;
    else if (GetFilePath(pidlFolder, pidl, path))
        Show(hwndOwner, path);
}
