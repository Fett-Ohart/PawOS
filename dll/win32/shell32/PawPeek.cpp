/*
 * PROJECT:     PawOS shell32
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Space in a folder shows what is in the file, in a window of its own (base/applications/pawkit/peek.cpp)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include <reactos/pawkit.h>
#include <reactos/pawtabcmd.h>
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
        !SendMessageTimeoutW(hwnd, PAWPEEK_OWNER, 0, 0, SMTO_NORMAL, 200, &owner) || (HWND)owner != hwndOwner)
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
        return SendMessageTimeoutW(hwnd, WM_COPYDATA, (WPARAM)hwndOwner, (LPARAM)&data, SMTO_NORMAL, 1000, &result) && result;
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

/* The paths of all of them, each with a zero at its end, and one more zero. *count is in letters. */
static BOOL GetPaths(LPCITEMIDLIST pidlFolder, UINT cidl, PCUITEMID_CHILD_ARRAY apidl, CComHeapPtr<WCHAR> &paths, SIZE_T *count)
{
    if (cidl > 100000 || !paths.Allocate((SIZE_T)cidl * MAX_PATH + 1))
        return FALSE;
    LPWSTR p = paths;
    for (UINT i = 0; i < cidl; i++)
    {
        if (!GetFilePath(pidlFolder, apidl[i], p))
            return FALSE;
        p += wcslen(p) + 1;
    }
    *p++ = 0;
    *count = p - (LPWSTR)paths;
    return TRUE;
}

/* More than one file is to be renamed. FALSE: the usual way, one of them in the folder itself */
BOOL PawKit_Rename(LPCITEMIDLIST pidlFolder, UINT cidl, PCUITEMID_CHILD_ARRAY apidl)
{
    HWND hwnd = FindWindowW(PAWKIT_CLASS, NULL);
    CComHeapPtr<WCHAR> paths;
    SIZE_T count;
    if (!hwnd || cidl < 2 || !GetPaths(pidlFolder, cidl, apidl, paths, &count))
        return FALSE;
    COPYDATASTRUCT data = { PAWKIT_RENAME, (DWORD)(count * sizeof(WCHAR)), (LPWSTR)paths };
    DWORD_PTR result = 0;
    DWORD pid;
    GetWindowThreadProcessId(hwnd, &pid);
    AllowSetForegroundWindow(pid);
    return SendMessageTimeoutW(hwnd, WM_COPYDATA, 0, (LPARAM)&data, SMTO_NORMAL, 5000, &result) && result;
}

/* For the menu, so it only looks at the names, and at not too many of them */
BOOL PawKit_ArePictures(LPCITEMIDLIST pidlFolder, UINT cidl, PCUITEMID_CHILD_ARRAY apidl)
{
    static const WCHAR endings[][6] = { L".jpg", L".jpeg", L".png", L".bmp", L".gif", L".tif", L".tiff", L".webp", L".avif" };
    WCHAR path[MAX_PATH];
    for (UINT i = 0; i < min(cidl, 200u); i++)
    {
        BOOL found = FALSE;
        if (!GetFilePath(pidlFolder, apidl[i], path))
            return FALSE;
        for (UINT j = 0; j < _countof(endings) && !found; j++)
            found = !_wcsicmp(PathFindExtensionW(path), endings[j]);
        if (!found)
            return FALSE;
    }
    return cidl > 0;
}

BOOL PawKit_MakeSmaller(LPCITEMIDLIST pidlFolder, UINT cidl, PCUITEMID_CHILD_ARRAY apidl)
{
    CComHeapPtr<WCHAR> paths;
    SIZE_T count;
    HANDLE hRead, hWrite;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    if (!GetPaths(pidlFolder, cidl, apidl, paths, &count) || !CreatePipe(&hRead, &hWrite, &sa, 0))
        return FALSE;
    SetHandleInformation(hWrite, HANDLE_FLAG_INHERIT, 0);

    WCHAR exe[MAX_PATH], cmdLine[MAX_PATH + 32];
    GetSystemDirectoryW(exe, _countof(exe));
    PathAppendW(exe, PAWPEEK_EXE);
    StringCchPrintfW(cmdLine, _countof(cmdLine), L"\"%s\" %s", exe, PAWPEEK_SMALLER);
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = hRead;
    BOOL done = CreateProcessW(exe, cmdLine, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    CloseHandle(hRead);
    if (done)
    {
        DWORD written;
        AllowSetForegroundWindow(pi.dwProcessId);
        done = WriteFile(hWrite, paths, (DWORD)(count * sizeof(WCHAR)), &written, NULL);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    CloseHandle(hWrite);
    return done;
}

/***** folder tabs, which live in browseui *****/

static IOleCommandTarget *GetTabs(IUnknown *site)
{
    CComPtr<IShellBrowser> browser;
    IOleCommandTarget *target = NULL;
    OLECMD command = { PAWTAB_OPEN, 0 };
    if (!site || FAILED(IUnknown_QueryService(site, SID_IShellBrowser, IID_PPV_ARG(IShellBrowser, &browser))) ||
        FAILED(browser->QueryInterface(IID_PPV_ARG(IOleCommandTarget, &target))))
    {
        return NULL;
    }
    if (SUCCEEDED(target->QueryStatus(&CGID_PawTabs, 1, &command, NULL)) && (command.cmdf & OLECMDF_ENABLED))
        return target;
    target->Release();
    return NULL;
}

BOOL PawTab_Can(IUnknown *site)
{
    CComPtr<IOleCommandTarget> tabs;
    tabs.Attach(GetTabs(site));
    return tabs != NULL;
}

BOOL PawTab_Open(IUnknown *site, LPCITEMIDLIST pidlFolder, UINT cidl, PCUITEMID_CHILD_ARRAY apidl)
{
    CComPtr<IOleCommandTarget> tabs;
    tabs.Attach(GetTabs(site));
    for (UINT i = 0; tabs && i < cidl; i++)
    {
        CComHeapPtr<ITEMIDLIST> pidl(ILCombine(pidlFolder, apidl[i]));
        VARIANT var;
        V_VT(&var) = VT_BYREF;
        V_BYREF(&var) = (LPITEMIDLIST)pidl;
        if (!pidl || FAILED(tabs->Exec(&CGID_PawTabs, PAWTAB_OPEN, OLECMDEXECOPT_DODEFAULT, &var, NULL)))
            return FALSE;
    }
    return tabs != NULL;
}
