/*
 * PROJECT:     PawOS shell32
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Color tags for files and folders
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * They are kept by path in the user's registry (sdk/include/reactos/pawtags.h), because FAT has no place for them in the
 * file. So they stay with a file as long as the shell hears about it moving.
 */

#include "precomp.h"
#include <math.h>
#include <reactos/pawtags.h>
#include "PawTags.h"

C_ASSERT(IDS_PAWTAG_RED == PAWTAG_FIRST_STRING);

static const COLORREF s_Colors[PAWTAG_COUNT] =
{
    RGB(229, 72, 77), RGB(240, 138, 50), RGB(233, 194, 58), RGB(70, 180, 94), RGB(62, 139, 240), RGB(160, 92, 224), RGB(142, 142, 152)
};

/***** the list *****/

static HKEY OpenTags(BOOL create)
{
    HKEY hKey = NULL;
    if (create)
        RegCreateKeyExW(HKEY_CURRENT_USER, PAWTAG_KEY, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &hKey, NULL);
    else
        RegOpenKeyExW(HKEY_CURRENT_USER, PAWTAG_KEY, 0, KEY_READ | KEY_WRITE, &hKey);
    return hKey;
}

static DWORD Get(HKEY hKey, LPCWSTR path)
{
    DWORD tags = 0, cb = sizeof(tags), type;
    if (RegQueryValueExW(hKey, path, NULL, &type, (LPBYTE)&tags, &cb) || type != REG_DWORD)
        return 0;
    return tags & ((1 << PAWTAG_COUNT) - 1);
}

static void Set(HKEY hKey, LPCWSTR path, DWORD tags)
{
    if (tags)
        RegSetValueExW(hKey, path, 0, REG_DWORD, (LPBYTE)&tags, sizeof(tags));
    else
        RegDeleteValueW(hKey, path);
}

void PawTag_Moved(LPCWSTR from, LPCWSTR to, BOOL folder)
{
    HKEY hKey = OpenTags(FALSE);
    if (!hKey)
        return;
    DWORD tags = Get(hKey, from);
    if (tags && wcscmp(from, to))
    {
        Set(hKey, from, 0);
        Set(hKey, to, tags);
    }

    /* and everything inside. First collect, because changing them while counting would lose some */
    CAtlArray<CStringW> inside;
    SIZE_T length = wcslen(from);
    WCHAR name[MAX_PATH + 1];
    DWORD cch = _countof(name);
    LSTATUS error;
    for (DWORD i = 0; folder && (error = RegEnumValueW(hKey, i, name, &cch, NULL, NULL, NULL, NULL)) != ERROR_NO_MORE_ITEMS; i++)
    {
        if (!error && cch > length && name[length] == L'\\' && !_wcsnicmp(name, from, length))
            inside.Add(name);
        else if (error && error != ERROR_MORE_DATA)
            break;
        cch = _countof(name);
    }
    for (SIZE_T i = 0; i < inside.GetCount(); i++)
    {
        tags = Get(hKey, inside[i]);
        Set(hKey, inside[i], 0);
        Set(hKey, CStringW(to) + inside[i].Mid((int)length), tags);
    }
    RegCloseKey(hKey);
}

void PawTag_Copied(LPCWSTR from, LPCWSTR to)
{
    HKEY hKey = OpenTags(FALSE);
    if (!hKey)
        return;
    DWORD tags = Get(hKey, from);
    if (tags)
        Set(hKey, to, tags);
    RegCloseKey(hKey);
}

void PawTag_Gone(LPCWSTR path)
{
    HKEY hKey = OpenTags(FALSE);
    if (!hKey)
        return;
    RegDeleteValueW(hKey, path);
    RegCloseKey(hKey);
}

/* Somebody tells the shell that a file has a new name. That includes files renamed by other programs in a folder that the
 * desktop keeps an eye on */
void PawTag_Notified(LONG event, UINT flags, LPCVOID item1, LPCVOID item2)
{
    WCHAR from[MAX_PATH] = L"", to[MAX_PATH] = L"";
    if (!(event & (SHCNE_RENAMEITEM | SHCNE_RENAMEFOLDER)) || !item1 || !item2)
        return;
    switch (flags & SHCNF_TYPE)
    {
        case SHCNF_PATHW:
            lstrcpynW(from, (LPCWSTR)item1, _countof(from));
            lstrcpynW(to, (LPCWSTR)item2, _countof(to));
            break;
        case SHCNF_PATHA:
            SHAnsiToUnicode((LPCSTR)item1, from, _countof(from));
            SHAnsiToUnicode((LPCSTR)item2, to, _countof(to));
            break;
        case SHCNF_IDLIST:
            SHGetPathFromIDListW((LPCITEMIDLIST)item1, from);
            SHGetPathFromIDListW((LPCITEMIDLIST)item2, to);
            break;
    }
    if (from[0] && to[0])
        PawTag_Moved(from, to, !!(event & SHCNE_RENAMEFOLDER));
}

static BOOL PathOf(LPCITEMIDLIST pidlFolder, PCUITEMID_CHILD pidl, LPWSTR path)
{
    CComHeapPtr<ITEMIDLIST> pidlFull(ILCombine(pidlFolder, pidl));
    return pidlFull && SHGetPathFromIDListW(pidlFull, path) && path[0];
}

/***** the dots *****/

static const INT DOT = 13;

/* One dot with smooth edges, its letters are already multiplied by how solid they are. overlapped: with a gap at the left */
static HBITMAP MakeDot(COLORREF color)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), DOT, -DOT, 1, 32, BI_RGB } };
    LPDWORD bits;
    HBITMAP hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (LPVOID *)&bits, NULL, 0);
    for (INT y = 0; hbm && y < DOT; y++)
    {
        for (INT x = 0; x < DOT; x++)
        {
            float dx = x + 0.5f - DOT / 2.0f, dy = y + 0.5f - DOT / 2.0f, far_ = sqrtf(dx * dx + dy * dy);
            float solid = min(1.0f, max(0.0f, 5.7f - far_)), inner = min(1.0f, max(0.0f, 4.7f - far_));
            /* the rim is darker, so it shows on light and on dark */
            float light = solid * (0.62f + 0.38f * inner);
            DWORD r = (DWORD)(GetRValue(color) * light), g = (DWORD)(GetGValue(color) * light), b = (DWORD)(GetBValue(color) * light);
            bits[y * DOT + x] = ((DWORD)(solid * 255) << 24) | (r << 16) | (g << 8) | b;
        }
    }
    return hbm;
}

static void DrawDot(HDC hdc, INT x, INT y, UINT tag)
{
    static HBITMAP s_Dots[PAWTAG_COUNT];
    if (!s_Dots[tag])
    {
        HBITMAP hbm = MakeDot(s_Colors[tag]);
        if (InterlockedCompareExchangePointer((PVOID *)&s_Dots[tag], hbm, NULL))
            DeleteObject(hbm);
    }
    /* two windows can draw at the same time, and a picture fits into only one of these at once */
    HDC hdcDot = CreateCompatibleDC(hdc);
    HGDIOBJ old = SelectObject(hdcDot, s_Dots[tag]);
    if (old)
    {
        BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        GdiAlphaBlend(hdc, x, y, DOT, DOT, hdcDot, 0, 0, DOT, DOT, blend);
        SelectObject(hdcDot, old);
    }
    DeleteDC(hdcDot);
}

BOOL PawTag_Any()
{
    DWORD count = 0;
    HKEY hKey = OpenTags(FALSE);
    if (!hKey)
        return FALSE;
    RegQueryInfoKeyW(hKey, NULL, NULL, NULL, NULL, NULL, NULL, &count, NULL, NULL, NULL, NULL);
    RegCloseKey(hKey);
    return count != 0;
}

void PawTag_Draw(HWND hwndList, HDC hdc, INT item, LPCITEMIDLIST pidlFolder, PCUITEMID_CHILD pidl)
{
    WCHAR path[MAX_PATH];
    HKEY hKey = pidl && PathOf(pidlFolder, pidl, path) ? OpenTags(FALSE) : NULL;
    if (!hKey)
        return;
    DWORD tags = Get(hKey, path);
    RegCloseKey(hKey);
    if (!tags)
        return;

    RECT rc;
    INT x, y;
    if (SendMessageW(hwndList, LVM_GETVIEW, 0, 0) == LV_VIEW_DETAILS)
    {
        /* at the end of the name's column */
        if (!ListView_GetItemRect(hwndList, item, &rc, LVIR_LABEL))
            return;
        x = rc.right - DOT - 4;
        y = (rc.top + rc.bottom - DOT) / 2;
    }
    else
    {
        /* on the lower right corner of the picture */
        if (!ListView_GetItemRect(hwndList, item, &rc, LVIR_ICON))
            return;
        INT size = min(rc.right - rc.left, rc.bottom - rc.top);
        x = (rc.left + rc.right + size) / 2 - DOT + 3;
        y = (rc.top + rc.bottom + size) / 2 - DOT + 1;
    }
    INT count = 0;
    for (UINT tag = 0; tag < PAWTAG_COUNT; tag++)
        count += (tags >> tag) & 1;
    x -= (count - 1) * 7;
    for (UINT tag = 0; tag < PAWTAG_COUNT; tag++)
    {
        if (tags & (1 << tag))
        {
            DrawDot(hdc, x, y, tag);
            x += 7;
        }
    }
}

/***** the window for the names *****/

static INT_PTR CALLBACK NamesProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    WCHAR name[PAWTAG_MAX_NAME], value[2] = L"0";
    switch (message)
    {
        case WM_INITDIALOG:
            for (UINT i = 0; i < PAWTAG_COUNT; i++)
            {
                PawTag_Name(i, name);
                SetDlgItemTextW(hwnd, IDC_PAWTAG_NAME + i, name);
                SendDlgItemMessageW(hwnd, IDC_PAWTAG_NAME + i, EM_LIMITTEXT, PAWTAG_MAX_NAME - 1, 0);
            }
            return TRUE;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            for (UINT i = 0; i < PAWTAG_COUNT; i++)
            {
                RECT rc;
                GetWindowRect(GetDlgItem(hwnd, IDC_PAWTAG_NAME + i), &rc);
                MapWindowPoints(NULL, hwnd, (LPPOINT)&rc, 2);
                DrawDot(hdc, rc.left - DOT - 8, (rc.top + rc.bottom - DOT) / 2, i);
            }
            EndPaint(hwnd, &ps);
            return TRUE;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK)
            {
                HKEY hKey;
                if (RegCreateKeyExW(HKEY_CURRENT_USER, PAWTAG_NAMES_KEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL))
                    return TRUE;
                for (UINT i = 0; i < PAWTAG_COUNT; i++)
                {
                    WCHAR usual[PAWTAG_MAX_NAME];
                    value[0] = (WCHAR)(L'0' + i);
                    GetDlgItemTextW(hwnd, IDC_PAWTAG_NAME + i, name, _countof(name));
                    StrTrimW(name, L" \t");
                    LoadStringW(shell32_hInstance, IDS_PAWTAG_RED + i, usual, _countof(usual));
                    /* an empty name or the usual one: the usual one, in whatever language comes later */
                    if (!name[0] || !wcscmp(name, usual))
                        RegDeleteValueW(hKey, value);
                    else
                        RegSetValueExW(hKey, value, 0, REG_SZ, (LPBYTE)name, (DWORD)(wcslen(name) + 1) * sizeof(WCHAR));
                }
                RegCloseKey(hKey);
            }
            if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)
                EndDialog(hwnd, LOWORD(wParam));
            return TRUE;
    }
    return FALSE;
}

/***** the menu *****/

BOOL PawTag_AddMenu(HMENU hMenu, UINT first, LPCITEMIDLIST pidlFolder, UINT cidl, PCUITEMID_CHILD_ARRAY apidl)
{
    WCHAR path[MAX_PATH], text[80];
    DWORD all = (1 << PAWTAG_COUNT) - 1, any = 0;
    HKEY hKey = OpenTags(FALSE);
    /* not too many of them, the menu shouldn't wait */
    for (UINT i = 0; i < min(cidl, 200u); i++)
    {
        if (!PathOf(pidlFolder, apidl[i], path) || PathIsRootW(path))
        {
            if (hKey)
                RegCloseKey(hKey);
            return FALSE;
        }
        DWORD tags = hKey ? Get(hKey, path) : 0;
        all &= tags;
        any |= tags;
    }
    if (hKey)
        RegCloseKey(hKey);

    HMENU hSub = CreatePopupMenu();
    if (!hSub)
        return FALSE;
    for (UINT i = 0; i < PAWTAG_COUNT; i++)
    {
        WCHAR name[PAWTAG_MAX_NAME];
        PawTag_Name(i, name);
        INT n = 0;
        for (LPCWSTR p = name; *p; p++)
        {
            if (*p == L'&')
                text[n++] = L'&';
            text[n++] = *p;
        }
        text[n] = 0;
        MENUITEMINFOW mii = { sizeof(mii), MIIM_ID | MIIM_STRING | MIIM_STATE | MIIM_BITMAP };
        mii.wID = first + IDM_PAWTAGS + i;
        mii.dwTypeData = text;
        mii.fState = (all & (1 << i)) ? MFS_CHECKED : 0;
        mii.hbmpItem = MakeDot(s_Colors[i]);     /* the menu deletes it */
        InsertMenuItemW(hSub, i, TRUE, &mii);
    }
    AppendMenuW(hSub, MF_SEPARATOR, 0, NULL);
    LoadStringW(shell32_hInstance, IDS_PAWTAG_NONE, text, _countof(text));
    AppendMenuW(hSub, any ? MF_STRING : MF_STRING | MF_GRAYED, first + IDM_PAWTAGS + PAWTAG_COUNT, text);
    LoadStringW(shell32_hInstance, IDS_PAWTAG_NAMES, text, _countof(text));
    AppendMenuW(hSub, MF_STRING, first + IDM_PAWTAGS + PAWTAG_COUNT + 1, text);

    LoadStringW(shell32_hInstance, IDS_PAWTAG_MENU, text, _countof(text));
    /* above the shell's own lines, whichever of them are there */
    INT count = GetMenuItemCount(hMenu), position;
    for (position = 0; position < count; position++)
    {
        UINT id = GetMenuItemID(hMenu, position);
        if (id >= first && id <= first + IDM_MOVETO)
            break;
    }
    MENUITEMINFOW next = { sizeof(next), MIIM_FTYPE };
    if (GetMenuItemInfoW(hMenu, position, TRUE, &next) && !(next.fType & MFT_SEPARATOR))
        InsertMenuW(hMenu, position, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
    if (InsertMenuW(hMenu, position, MF_BYPOSITION | MF_POPUP | MF_STRING, (UINT_PTR)hSub, text))
        return TRUE;
    DestroyMenu(hSub);
    return FALSE;
}

HRESULT PawTag_Command(UINT command, HWND hwnd, LPCITEMIDLIST pidlFolder, UINT cidl, PCUITEMID_CHILD_ARRAY apidl)
{
    WCHAR path[MAX_PATH];
    if (command == PAWTAG_COUNT + 1)
    {
        DialogBoxW(shell32_hInstance, MAKEINTRESOURCEW(IDD_PAWTAG_NAMES), hwnd, NamesProc);
        return S_OK;
    }
    HKEY hKey = OpenTags(TRUE);
    if (!hKey)
        return E_FAIL;
    DWORD tag = command < PAWTAG_COUNT ? 1 << command : 0;
    BOOL all = TRUE;
    for (UINT i = 0; tag && all && i < cidl; i++)
        all = PathOf(pidlFolder, apidl[i], path) && (Get(hKey, path) & tag);
    for (UINT i = 0; i < cidl; i++)
    {
        if (!PathOf(pidlFolder, apidl[i], path))
            continue;
        DWORD old = Get(hKey, path), tags = !tag ? 0 : all ? old & ~tag : old | tag;
        if (tags == old)
            continue;
        Set(hKey, path, tags);
        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, path, NULL);
    }
    RegCloseKey(hKey);
    return S_OK;
}
