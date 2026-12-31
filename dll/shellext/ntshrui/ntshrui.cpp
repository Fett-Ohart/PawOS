/*
 * PROJECT:     PawOS folder sharing in Explorer
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Sharing tab of folders and drives, and "Sharing and Security..."
 *
 * Only writes down what the user wants. The sharing itself is a service:
 * base/services/pawshare
 */
#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winsvc.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <lmcons.h>
#include <atlbase.h>
#include <atlcom.h>
#include <atlstr.h>
#include <stdio.h>
#include "resource.h"

extern "C"
{
#include "../../../base/services/pawshare/settings.h"
}

#define NOTHING_NEW L"\x25cf\x25cf\x25cf\x25cf\x25cf\x25cf\x25cf\x25cf"
#define MIN_PASSWORD 8

// {f81e9010-6ea4-11ce-a7ff-00aa003ca9f6}, as in Windows
static const CLSID CLSID_Sharing =
    { 0xf81e9010, 0x6ea4, 0x11ce, { 0xa7, 0xff, 0x00, 0xaa, 0x00, 0x3c, 0xa9, 0xf6 } };

static HINSTANCE g_hInstance;
static LONG g_Pages;
static WCHAR g_OpenFor[MAX_PATH];   // the menu was used for this one: start with our tab

static CStringW
Text(UINT id)
{
    WCHAR text[300];
    LoadStringW(g_hInstance, id, text, _countof(text));
    return text;
}

static void
Say(HWND hwnd, const CStringW &what, UINT icon = MB_ICONEXCLAMATION)
{
    MessageBoxW(GetParent(hwnd), what, Text(IDS_TITLE), MB_OK | icon);
}

static BOOL
FindShare(PCWSTR path, SHARE *found)
{
    CHeapPtr<SHARE> all;
    if (!all.Allocate(PAWSHARE_MAX))
        return FALSE;
    DWORD count = SharesRead(all, PAWSHARE_MAX);
    for (DWORD i = 0; i < count; i++)
    {
        if (!lstrcmpiW(all[i].path, path))
        {
            if (found)
                *found = all[i];
            return TRUE;
        }
    }
    return FALSE;
}

// Whoever gets into a shared folder also sees everything inside it
static BOOL
FindShareAround(PCWSTR path, SHARE *found)
{
    CHeapPtr<SHARE> all;
    if (!all.Allocate(PAWSHARE_MAX))
        return FALSE;
    DWORD count = SharesRead(all, PAWSHARE_MAX);
    for (DWORD i = 0; i < count; i++)
    {
        int length = lstrlenW(all[i].path);
        while (length && all[i].path[length - 1] == L'\\')
            length--;
        if (length && !StrCmpNIW(all[i].path, path, length) && path[length] == L'\\' && path[length + 1])
        {
            *found = all[i];
            return TRUE;
        }
    }
    return FALSE;
}

// The drive or folder that PawOS is in, everything inside its folder, and other PCs' folders
static BOOL
IsForbidden(PCWSTR path)
{
    WCHAR system[MAX_PATH], root[4];

    if (!GetWindowsDirectoryW(system, _countof(system)) || path[0] == L'\\' || path[1] != L':')
        return TRUE;
    lstrcpynW(root, path, _countof(root));
    if (GetDriveTypeW(root) == DRIVE_REMOTE)
        return TRUE;
    int length = lstrlenW(path);
    while (length && path[length - 1] == L'\\')
        length--;
    // "C:" is a part of "C:\ReactOS", and that is a part of "C:\ReactOS\system32"
    if (!StrCmpNIW(path, system, length) && (!system[length] || system[length] == L'\\'))
        return TRUE;
    int own = lstrlenW(system);
    return !StrCmpNIW(path, system, own) && path[own] == L'\\';
}

static BOOL
MayChange()
{
    HKEY key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\pawshare", 0, KEY_WRITE, &key))
        return FALSE;
    RegCloseKey(key);
    return TRUE;
}

/* ---- the page ---- */

struct CPage
{
    WCHAR m_Path[MAX_PATH];
    SHARE m_Share;
    BOOL m_Shared, m_HasPassword, m_Filling, m_Locked;
    BOOL m_NewPassword, m_Changed;
    WCHAR m_User[64];
    NETWORK m_Networks[8];
    DWORD m_NetworkCount;
    HWND m_hWnd;

    void Init(HWND hwnd);
    void Enable();
    void Status();
    BOOL Apply();
    void Touch()
    {
        if (m_Filling)
            return;
        m_Changed = TRUE;
        PropSheet_Changed(GetParent(m_hWnd), m_hWnd);
    }
    BOOL Ticked(int id) { return IsDlgButtonChecked(m_hWnd, id) == BST_CHECKED; }
};

void
CPage::Init(HWND hwnd)
{
    HWND list = GetDlgItem(hwnd, IDC_NETWORKS);
    CStringW status;

    m_hWnd = hwnd;
    m_Filling = TRUE;
    m_Shared = FindShare(m_Path, &m_Share);
    PersonRead(m_User);
    m_HasPassword = m_User[0] != 0;
    if (!m_HasPassword)
    {
        DWORD size = _countof(m_User);
        if (!GetUserNameW(m_User, &size))
            m_User[0] = 0;
    }
    if (!m_Shared)
    {
        // "E:\" becomes E, "C:\Family pictures" becomes "Family pictures"
        PCWSTR name = PathIsRootW(m_Path) ? m_Path : PathFindFileNameW(m_Path);
        lstrcpynW(m_Share.name, name, _countof(m_Share.name));
        if (PathIsRootW(m_Path))
            m_Share.name[1] = 0;
        m_Share.readonly = TRUE;
    }

    SendDlgItemMessageW(hwnd, IDC_NAME, EM_LIMITTEXT, _countof(m_Share.name) - 1, 0);
    SendDlgItemMessageW(hwnd, IDC_USER, EM_LIMITTEXT, _countof(m_User) - 1, 0);
    SendDlgItemMessageW(hwnd, IDC_PASSWORD, EM_LIMITTEXT, 127, 0);
    CheckDlgButton(hwnd, IDC_SHARE, m_Shared ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHANGE, m_Share.readonly ? BST_UNCHECKED : BST_CHECKED);
    SetDlgItemTextW(hwnd, IDC_NAME, m_Share.name);
    SetDlgItemTextW(hwnd, IDC_USER, m_User);
    if (m_HasPassword)
        SetDlgItemTextW(hwnd, IDC_PASSWORD, NOTHING_NEW);

    RECT rc;
    GetClientRect(list, &rc);
    LVCOLUMNW column = { LVCF_WIDTH };
    column.cx = rc.right;
    SendMessageW(list, LVM_INSERTCOLUMNW, 0, (LPARAM)&column);
    ListView_SetExtendedListViewStyle(list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
    m_NetworkCount = NetworksRead(m_Networks, _countof(m_Networks));
    for (DWORD i = 0; i < m_NetworkCount; i++)
    {
        const BYTE *a = (const BYTE *)&m_Networks[i].address;
        CStringW address, line;
        LVITEMW item = { LVIF_TEXT };

        address.Format(L"%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
        line.Format(Text(IDS_NETWORK), m_Networks[i].card, (PCWSTR)address);
        item.iItem = i;
        item.pszText = const_cast<PWSTR>((PCWSTR)line);
        SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&item);
        ListView_SetCheckState(list, i, m_Networks[i].home == 1);
    }

    if (!m_Shared && IsForbidden(m_Path))
        m_Locked = IDS_FORBIDDEN;
    else if (!MayChange())
        m_Locked = IDS_NO_ADMIN;
    m_Filling = FALSE;
    Enable();
    Status();
}

void
CPage::Enable()
{
    static const int parts[] = { IDC_NAME_LABEL, IDC_NAME, IDC_CHANGE, IDC_USER_LABEL, IDC_USER,
                                 IDC_PASSWORD_LABEL, IDC_PASSWORD, IDC_USER_NOTE, IDC_NETWORKS };
    BOOL on = !m_Locked && Ticked(IDC_SHARE);

    EnableWindow(GetDlgItem(m_hWnd, IDC_SHARE), !m_Locked);
    for (UINT i = 0; i < _countof(parts); i++)
        EnableWindow(GetDlgItem(m_hWnd, parts[i]), on);
}

void
CPage::Status()
{
    CStringW line;
    SHARE around;

    if (m_Locked)
    {
        line = Text(m_Locked);
    }
    else if (!m_Shared)
    {
        if (FindShareAround(m_Path, &around))
            line.Format(Text(IDS_INSIDE), around.path);
        else
            line = Text(m_NetworkCount ? IDS_NOT_SHARED : IDS_NO_CARD);
    }
    else
    {
        CStringW all;
        for (DWORD i = 0; i < m_NetworkCount; i++)
        {
            const BYTE *a = (const BYTE *)&m_Networks[i].address;
            CStringW one;
            if (m_Networks[i].home != 1)
                continue;
            one.Format(L"%s\\\\%u.%u.%u.%u\\%s", all.IsEmpty() ? L"" : L"\n", a[0], a[1], a[2], a[3], m_Share.name);
            all += one;
        }
        if (all.IsEmpty())
            line = Text(m_NetworkCount ? IDS_NOT_HOME : IDS_NO_CARD);
        else
            line.Format(Text(IDS_ADDRESS), (PCWSTR)all);
    }
    SetDlgItemTextW(m_hWnd, IDC_STATUS, line);
}

// FALSE: the user has to change something first
BOOL
CPage::Apply()
{
    HWND list = GetDlgItem(m_hWnd, IDC_NETWORKS);
    WCHAR user[64], password[128];
    SHARE wish = m_Share, other;
    LONG error = 0;

    if (!m_Changed || m_Locked)
        return TRUE;

    if (!Ticked(IDC_SHARE))
    {
        if (m_Shared)
            error = ShareRemove(m_Share.name);
    }
    else
    {
        BOOL home = FALSE;

        GetDlgItemTextW(m_hWnd, IDC_NAME, wish.name, _countof(wish.name));
        StrTrimW(wish.name, L" .");
        GetDlgItemTextW(m_hWnd, IDC_USER, user, _countof(user));
        StrTrimW(user, L" ");
        GetDlgItemTextW(m_hWnd, IDC_PASSWORD, password, _countof(password));
        lstrcpynW(wish.path, m_Path, _countof(wish.path));
        wish.readonly = !Ticked(IDC_CHANGE);

        if (!wish.name[0] || StrPBrkW(wish.name, L"\\/:*?\"<>|") || !lstrcmpiW(wish.name, L"IPC$"))
        {
            Say(m_hWnd, Text(IDS_BAD_NAME));
            SetFocus(GetDlgItem(m_hWnd, IDC_NAME));
            return FALSE;
        }
        CHeapPtr<SHARE> all;
        DWORD count = all.Allocate(PAWSHARE_MAX) ? SharesRead(all, PAWSHARE_MAX) : 0;
        for (DWORD i = 0; i < count; i++)
        {
            other = all[i];
            if (!lstrcmpiW(other.name, wish.name) && lstrcmpiW(other.path, m_Path))
            {
                CStringW line;
                line.Format(Text(IDS_TAKEN_NAME), wish.name);
                Say(m_hWnd, line);
                SetFocus(GetDlgItem(m_hWnd, IDC_NAME));
                return FALSE;
            }
        }
        if (!m_Shared && count == PAWSHARE_MAX)
        {
            Say(m_hWnd, Text(IDS_FULL));
            return FALSE;
        }
        if (!user[0])
        {
            Say(m_hWnd, Text(IDS_NO_USER));
            SetFocus(GetDlgItem(m_hWnd, IDC_USER));
            return FALSE;
        }
        if ((m_NewPassword || !m_HasPassword) && lstrlenW(password) < MIN_PASSWORD)
        {
            Say(m_hWnd, Text(IDS_SHORT_PASSWORD));
            SetFocus(GetDlgItem(m_hWnd, IDC_PASSWORD));
            return FALSE;
        }
        for (DWORD i = 0; i < m_NetworkCount; i++)
            home |= ListView_GetCheckState(list, i);
        if (!home && m_NetworkCount)
        {
            Say(m_hWnd, Text(IDS_NO_NETWORK));
            SetFocus(list);
            return FALSE;
        }

        // The password first, so that nothing is ever shared with an old one
        if (m_NewPassword || !m_HasPassword)
            error = PersonWrite(user, password);
        else if (lstrcmpW(user, m_User))
            error = PersonRename(user);
        SecureZeroMemory(password, sizeof(password));
        for (DWORD i = 0; !error && i < m_NetworkCount; i++)
        {
            DWORD now = ListView_GetCheckState(list, i) ? 1 : 2;
            if (now == m_Networks[i].home || (now == 2 && !m_Networks[i].home))
                continue;
            error = NetworkSetHome(m_Networks[i].key, now);
            if (!error)
                m_Networks[i].home = now;
        }
        if (!error && m_Shared && lstrcmpiW(wish.name, m_Share.name))
            error = ShareRemove(m_Share.name);
        if (!error)
            error = ShareAdd(&wish);
        if (!error)
        {
            lstrcpynW(m_User, user, _countof(m_User));
            m_HasPassword = TRUE;
            m_Share = wish;
        }
    }

    if (!error)
        error = SharingApply();
    m_Shared = FindShare(m_Path, NULL);
    if (error)
    {
        WCHAR why[300] = L"";
        CStringW line;
        FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0,
                       why, _countof(why), NULL);
        line.Format(Text(IDS_FAILED), why);
        Say(m_hWnd, line, MB_ICONERROR);
        return FALSE;
    }
    SHChangeNotify(SHCNE_NETSHARE, SHCNF_PATHW, m_Path, NULL);
    m_Changed = m_NewPassword = FALSE;
    m_Filling = TRUE;
    SetDlgItemTextW(m_hWnd, IDC_NAME, m_Share.name);
    SetDlgItemTextW(m_hWnd, IDC_PASSWORD, m_HasPassword ? NOTHING_NEW : L"");
    m_Filling = FALSE;
    Status();
    return TRUE;
}

static INT_PTR CALLBACK
PageProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    CPage *page = (CPage *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (msg)
    {
        case WM_INITDIALOG:
            page = (CPage *)((PROPSHEETPAGEW *)lParam)->lParam;
            SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)page);
            page->Init(hwnd);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_SHARE:
                    page->Enable();
                    page->Touch();
                    break;
                case IDC_CHANGE:
                    page->Touch();
                    break;
                case IDC_NAME:
                case IDC_USER:
                    if (HIWORD(wParam) == EN_CHANGE && page)
                        page->Touch();
                    break;
                case IDC_PASSWORD:
                    if (HIWORD(wParam) == EN_CHANGE && page && !page->m_Filling)
                    {
                        page->m_NewPassword = TRUE;
                        page->Touch();
                    }
                    else if (HIWORD(wParam) == EN_SETFOCUS)
                    {
                        // Half of the dots and half of a new password make no sense
                        PostMessageW((HWND)lParam, EM_SETSEL, 0, -1);
                    }
                    break;
            }
            return TRUE;

        case WM_NOTIFY:
        {
            NMHDR *header = (NMHDR *)lParam;
            if (header->idFrom == IDC_NETWORKS && header->code == LVN_ITEMCHANGED)
            {
                NMLISTVIEW *item = (NMLISTVIEW *)lParam;
                if ((item->uNewState ^ item->uOldState) & LVIS_STATEIMAGEMASK && page)
                    page->Touch();
            }
            else if (header->code == PSN_APPLY)
            {
                SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, page->Apply() ? PSNRET_NOERROR : PSNRET_INVALID_NOCHANGEPAGE);
                return TRUE;
            }
            break;
        }
    }
    return FALSE;
}

static UINT CALLBACK
PageCallback(HWND, UINT msg, PROPSHEETPAGEW *sheet)
{
    if (msg == PSPCB_RELEASE)
    {
        CPage *page = (CPage *)sheet->lParam;
        SecureZeroMemory(page, sizeof(*page));
        LocalFree(page);
        InterlockedDecrement(&g_Pages);
    }
    return TRUE;
}

/* ---- what Explorer talks to ---- */

class CSharing :
    public CComCoClass<CSharing, &CLSID_Sharing>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IShellExtInit,
    public IShellPropSheetExt,
    public IContextMenu
{
    WCHAR m_Path[MAX_PATH];

public:
    CSharing() { m_Path[0] = 0; }

    STDMETHODIMP Initialize(PCIDLIST_ABSOLUTE, IDataObject *object, HKEY) override
    {
        FORMATETC format = { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        STGMEDIUM medium;

        m_Path[0] = 0;
        if (!object || FAILED(object->GetData(&format, &medium)))
            return E_INVALIDARG;
        HDROP drop = (HDROP)medium.hGlobal;
        if (DragQueryFileW(drop, ~0u, NULL, 0) != 1 || !DragQueryFileW(drop, 0, m_Path, _countof(m_Path)) ||
            !PathIsDirectoryW(m_Path) || PathIsNetworkPathW(m_Path))
        {
            m_Path[0] = 0;
        }
        ReleaseStgMedium(&medium);
        return m_Path[0] ? S_OK : E_INVALIDARG;
    }

    STDMETHODIMP AddPages(LPFNADDPROPSHEETPAGE add, LPARAM lParam) override
    {
        CPage *page = (CPage *)LocalAlloc(LPTR, sizeof(CPage));
        if (!page)
            return E_OUTOFMEMORY;
        lstrcpynW(page->m_Path, m_Path, _countof(page->m_Path));

        PROPSHEETPAGEW sheet = { sizeof(sheet), PSP_USECALLBACK };
        sheet.hInstance = g_hInstance;
        sheet.pszTemplate = MAKEINTRESOURCEW(IDD_SHARING);
        sheet.pfnDlgProc = PageProc;
        sheet.pfnCallback = PageCallback;
        sheet.lParam = (LPARAM)page;
        InterlockedIncrement(&g_Pages);
        HPROPSHEETPAGE handle = CreatePropertySheetPageW(&sheet);
        if (!handle)
        {
            InterlockedDecrement(&g_Pages);
            LocalFree(page);
            return E_FAIL;
        }
        if (!add(handle, lParam))
        {
            DestroyPropertySheetPage(handle);
            return E_FAIL;
        }
        // The number of the page to begin with, counted from 1 among ours
        BOOL first = !lstrcmpiW(g_OpenFor, m_Path);
        g_OpenFor[0] = 0;
        return first ? 1 : S_OK;
    }

    STDMETHODIMP ReplacePage(UINT, LPFNADDPROPSHEETPAGE, LPARAM) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP QueryContextMenu(HMENU menu, UINT index, UINT first, UINT, UINT flags) override
    {
        if (flags & (CMF_DEFAULTONLY | CMF_VERBSONLY) || IsForbidden(m_Path))
            return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);
        if (!InsertMenuW(menu, index, MF_BYPOSITION | MF_STRING, first, Text(IDS_MENU)))
            return HRESULT_FROM_WIN32(GetLastError());
        return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 1);
    }

    STDMETHODIMP InvokeCommand(LPCMINVOKECOMMANDINFO info) override
    {
        if (!IS_INTRESOURCE(info->lpVerb) || LOWORD(info->lpVerb) != 0)
            return E_FAIL;
        lstrcpynW(g_OpenFor, m_Path, _countof(g_OpenFor));
        return SHObjectProperties(info->hwnd, SHOP_FILEPATH, m_Path, NULL) ? S_OK : E_FAIL;
    }

    STDMETHODIMP GetCommandString(UINT_PTR, UINT, UINT *, LPSTR, UINT) override
    {
        return E_NOTIMPL;
    }

    DECLARE_REGISTRY_RESOURCEID(IDR_SHARING)
    DECLARE_NOT_AGGREGATABLE(CSharing)
    DECLARE_PROTECT_FINAL_CONSTRUCT()

    BEGIN_COM_MAP(CSharing)
        COM_INTERFACE_ENTRY_IID(IID_IShellExtInit, IShellExtInit)
        COM_INTERFACE_ENTRY_IID(IID_IShellPropSheetExt, IShellPropSheetExt)
        COM_INTERFACE_ENTRY_IID(IID_IContextMenu, IContextMenu)
    END_COM_MAP()
};

BEGIN_OBJECT_MAP(ObjectMap)
    OBJECT_ENTRY(CLSID_Sharing, CSharing)
END_OBJECT_MAP()

static CComModule g_Module;

EXTERN_C BOOL WINAPI
DllMain(HINSTANCE hInstance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(hInstance);
        g_hInstance = hInstance;
        g_Module.Init(ObjectMap, hInstance, NULL);
    }
    else if (reason == DLL_PROCESS_DETACH)
    {
        g_Module.Term();
    }
    return TRUE;
}

STDAPI DllCanUnloadNow()
{
    return g_Pages ? S_FALSE : g_Module.DllCanUnloadNow();
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, LPVOID *object)
{
    return g_Module.DllGetClassObject(clsid, iid, object);
}

STDAPI DllRegisterServer()
{
    return g_Module.DllRegisterServer(FALSE);
}

STDAPI DllUnregisterServer()
{
    return g_Module.DllUnregisterServer(FALSE);
}

EXTERN_C BOOL WINAPI
IsPathSharedW(LPCWSTR path, BOOL)
{
    return path && FindShare(path, NULL);
}

EXTERN_C BOOL WINAPI
IsPathSharedA(LPCSTR path, BOOL refresh)
{
    return path && IsPathSharedW(CStringW(path), refresh);
}
