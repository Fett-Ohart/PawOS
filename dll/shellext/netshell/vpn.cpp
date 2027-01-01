/*
 * PROJECT:     PawOS Shell
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     VPN connections in Network Connections and beside the clock
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"

#include <ras.h>
#include <raserror.h>

/* {5C3E1A7B-6D0F-4E54-9D1C-2B7A8E40C6F1}: not a connection, but the wizard that makes one */
const GUID GUID_NewConnection = { 0x5c3e1a7b, 0x6d0f, 0x4e54, { 0x9d, 0x1c, 0x2b, 0x7a, 0x8e, 0x40, 0xc6, 0xf1 } };

/* The windows are in a program of their own, so that they can't hold up or take down the desktop */
HRESULT RunRasPhone(HWND hwnd, PCWSTR pszVerb, PCWSTR pszPhonebook, PCWSTR pszName)
{
    WCHAR szPath[MAX_PATH];
    CStringW strArgs(pszVerb);
    SHELLEXECUTEINFOW sei = { sizeof(sei) };

    if (pszPhonebook && *pszPhonebook)
        strArgs += CStringW(L" -f \"") + pszPhonebook + L"\"";
    if (pszName)
        strArgs += CStringW(L" \"") + pszName + L"\"";
    GetSystemDirectoryW(szPath, ARRAYSIZE(szPath));
    StringCchCatW(szPath, ARRAYSIZE(szPath), L"\\rasphone.exe");
    sei.hwnd = hwnd;
    sei.lpFile = szPath;
    sei.lpParameters = strArgs;
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

/* The virtual card that a VPN uses. People see the connection instead */
BOOL IsVpnCard(PCWSTR pszGuid)
{
    CStringW strKey(L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\");
    DWORD dwValue = 0, cb = sizeof(dwValue);

    strKey += pszGuid;
    return SHGetValueW(HKEY_LOCAL_MACHINE, strKey, L"VpnCard", NULL, &dwValue, &cb) == ERROR_SUCCESS && dwValue;
}

/* Those that are up or coming up; to be freed */
static RASCONNW *GetLinks(DWORD *pCount)
{
    DWORD cb = 0;
    RASCONNW *pLinks;

    *pCount = 0;
    RasEnumConnectionsW(NULL, &cb, pCount);
    *pCount = 0;
    if (!cb)
        return NULL;
    cb += 2 * sizeof(RASCONNW);
    pLinks = static_cast<RASCONNW *>(calloc(1, cb));
    if (!pLinks)
        return NULL;
    pLinks->dwSize = sizeof(RASCONNW);
    if (RasEnumConnectionsW(pLinks, &cb, pCount) == ERROR_SUCCESS)
        return pLinks;
    *pCount = 0;
    free(pLinks);
    return NULL;
}

static NETCON_STATUS GetVpnStatus(const RASCONNW *pLinks, DWORD cLinks, PCWSTR pszPhonebook, PCWSTR pszName,
                                  HRASCONN *phLink = NULL)
{
    for (DWORD i = 0; i < cLinks; i++)
    {
        if (_wcsicmp(pLinks[i].szEntryName, pszName) || _wcsicmp(pLinks[i].szPhonebook, pszPhonebook))
            continue;
        RASCONNSTATUSW Status = { sizeof(Status) };
        if (phLink)
            *phLink = pLinks[i].hrasconn;
        if (RasGetConnectStatusW(pLinks[i].hrasconn, &Status) == ERROR_SUCCESS)
            return Status.rasconnstate == RASCS_Connected ? NCS_CONNECTED : NCS_CONNECTING;
    }
    return NCS_DISCONNECTED;
}

static PWSTR CoCopy(PCWSTR psz)
{
    SIZE_T cb = (wcslen(psz) + 1) * sizeof(WCHAR);
    PWSTR pszNew = static_cast<PWSTR>(CoTaskMemAlloc(cb));

    if (pszNew)
        CopyMemory(pszNew, psz, cb);
    return pszNew;
}

/* Adds what is in the phonebooks to the end of the list */
void EnumerateVpns(PINetConnectionItem *ppHead)
{
    DWORD cb = 0, cEntries = 0, cLinks;
    LPRASENTRYNAMEW pNames;
    RASCONNW *pLinks;
    PINetConnectionItem pNew;

    while (*ppHead)
        ppHead = &(*ppHead)->Next;
    RasEnumEntriesW(NULL, NULL, NULL, &cb, &cEntries);
    if (!cb)
        return;
    pNames = static_cast<LPRASENTRYNAMEW>(calloc(1, cb));
    if (!pNames)
        return;
    pNames->dwSize = sizeof(*pNames);
    if (RasEnumEntriesW(NULL, NULL, pNames, &cb, &cEntries) != ERROR_SUCCESS)
        cEntries = 0;
    pLinks = GetLinks(&cLinks);
    CHeapPtr<RASENTRYW, CCRTAllocator> pEntry;
    pEntry.AllocateBytes(sizeof(RASENTRYW));
    for (DWORD i = 0; i < cEntries && pEntry; i++)
    {
        ZeroMemory(pEntry, sizeof(RASENTRYW));
        pEntry->dwSize = sizeof(RASENTRYW);
        cb = sizeof(RASENTRYW);
        if (RasGetEntryPropertiesW(pNames[i].szPhonebookPath, pNames[i].szEntryName, pEntry, &cb, NULL, NULL))
            continue;
        pNew = static_cast<PINetConnectionItem>(CoTaskMemAlloc(sizeof(*pNew)));
        if (!pNew)
            break;
        ZeroMemory(pNew, sizeof(*pNew));
        pNew->pszPhonebook = CoCopy(pNames[i].szPhonebookPath);
        pNew->Props.guidId = pEntry->guidId;
        pNew->Props.MediaType = NCM_TUNNEL;
        pNew->Props.pszwName = CoCopy(pNames[i].szEntryName);
        pNew->Props.pszwDeviceName = CoCopy(pEntry->szDeviceName);
        pNew->Props.Status = GetVpnStatus(pLinks, cLinks, pNames[i].szPhonebookPath, pNames[i].szEntryName);
        pNew->Props.dwCharacter = NCCF_OUTGOING_ONLY | NCCF_SHOW_ICON;
        if (pNames[i].dwFlags & REN_AllUsers)
            pNew->Props.dwCharacter |= NCCF_ALL_USERS;
        if (!(pNames[i].dwFlags & REN_AllUsers) || IsUserAnAdmin())
            pNew->Props.dwCharacter |= NCCF_ALLOW_RENAME | NCCF_ALLOW_REMOVAL;
        *ppHead = pNew;
        ppHead = &pNew->Next;
    }
    free(pLinks);
    free(pNames);
}

/* ONE OF THEM ****************************************************************/

class CVpnConnection:
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public INetConnection
{
    private:
        NETCON_PROPERTIES m_Props;
        CStringW m_strName, m_strDevice, m_strPhonebook;

    public:
        HRESULT WINAPI Initialize(PINetConnectionItem pItem)
        {
            m_Props = pItem->Props;
            m_strName = pItem->Props.pszwName;
            m_strDevice = pItem->Props.pszwDeviceName;
            m_strPhonebook = pItem->pszPhonebook;
            return S_OK;
        }

        STDMETHOD(Connect)() override
        {
            return RunRasPhone(NULL, L"-d", m_strPhonebook, m_strName);
        }

        STDMETHOD(Disconnect)() override
        {
            return RunRasPhone(NULL, L"-h", m_strPhonebook, m_strName);
        }

        STDMETHOD(Delete)() override
        {
            DWORD dwError = RasDeleteEntryW(m_strPhonebook, m_strName);
            return HRESULT_FROM_WIN32(dwError);
        }

        STDMETHOD(Duplicate)(LPCWSTR pszwDuplicateName, INetConnection **ppCon) override
        {
            return E_NOTIMPL;
        }

        STDMETHOD(GetProperties)(NETCON_PROPERTIES **ppProps) override
        {
            NETCON_PROPERTIES *pProps;
            RASCONNW *pLinks;
            DWORD cLinks;

            if (!ppProps)
                return E_POINTER;
            pProps = static_cast<NETCON_PROPERTIES *>(CoTaskMemAlloc(sizeof(*pProps)));
            if (!pProps)
                return E_OUTOFMEMORY;
            *pProps = m_Props;
            pProps->pszwName = CoCopy(m_strName);
            pProps->pszwDeviceName = CoCopy(m_strDevice);
            pLinks = GetLinks(&cLinks);
            pProps->Status = GetVpnStatus(pLinks, cLinks, m_strPhonebook, m_strName);
            free(pLinks);
            *ppProps = pProps;
            return S_OK;
        }

        STDMETHOD(GetUiObjectClassId)(CLSID *pclsid) override
        {
            return E_NOTIMPL;
        }

        STDMETHOD(Rename)(LPCWSTR pszwNewName) override
        {
            DWORD dwError;

            if (!pszwNewName || !*pszwNewName || !wcscmp(pszwNewName, m_strName))
                return S_OK;
            dwError = RasRenameEntryW(m_strPhonebook, m_strName, pszwNewName);
            if (dwError != ERROR_SUCCESS)
            {
                WCHAR szError[512];
                if (RasGetErrorStringW(dwError, szError, ARRAYSIZE(szError)) == ERROR_SUCCESS)
                    MessageBoxW(NULL, szError, pszwNewName, MB_ICONEXCLAMATION | MB_SETFOREGROUND);
                return HRESULT_FROM_WIN32(dwError);
            }
            m_strName = pszwNewName;
            return S_OK;
        }

        PCWSTR Phonebook() { return m_strPhonebook; }

        DECLARE_NOT_AGGREGATABLE(CVpnConnection)
        DECLARE_PROTECT_FINAL_CONSTRUCT()

        BEGIN_COM_MAP(CVpnConnection)
            COM_INTERFACE_ENTRY_IID(IID_INetConnection, INetConnection)
        END_COM_MAP()
};

HRESULT CVpnConnection_CreateInstance(PINetConnectionItem pItem, REFIID riid, LPVOID *ppv)
{
    return ShellObjectCreatorInit<CVpnConnection>(pItem, riid, ppv);
}

/* From the menu of its icon */
HRESULT VpnCommand(INetConnection *pCon, PCWSTR pszVerb, HWND hwnd)
{
    NETCON_PROPERTIES *pProps;
    HRESULT hr = pCon->GetProperties(&pProps);

    if (FAILED(hr))
        return hr;
    hr = RunRasPhone(hwnd, pszVerb, static_cast<CVpnConnection *>(pCon)->Phonebook(), pProps->pszwName);
    NcFreeNetconProperties(pProps);
    return hr;
}

/* BESIDE THE CLOCK ***********************************************************/

#define WM_VPNICON      (WM_USER + 1)
#define MAX_VPNICONS    8
#define VPNTRAY_CLASS   L"PawVpnTray"

struct VPNICON
{
    HRASCONN hLink;
    BOOL bSeen;
    WCHAR szName[RAS_MaxEntryName + 1];
    WCHAR szPhonebook[MAX_PATH];
};
static VPNICON s_Icons[MAX_VPNICONS];

static CStringW VpnText(UINT uId, PCWSTR pszName = NULL)
{
    CStringW strText;
    strText.LoadString(netshell_hInstance, uId);
    if (pszName)
        strText.Replace(L"%1", pszName);
    return strText;
}

static void UpdateVpnIcons(HWND hwnd, BOOL bTell)
{
    DWORD cLinks, i, j;
    RASCONNW *pLinks = GetLinks(&cLinks);
    NOTIFYICONDATAW nid = { sizeof(nid) };
    BOOL bChanged = FALSE;

    nid.hWnd = hwnd;
    for (j = 0; j < MAX_VPNICONS; j++)
        s_Icons[j].bSeen = FALSE;
    for (i = 0; i < cLinks; i++)
    {
        RASCONNSTATUSW Status = { sizeof(Status) };
        if (RasGetConnectStatusW(pLinks[i].hrasconn, &Status) || Status.rasconnstate != RASCS_Connected)
            continue;
        for (j = 0; j < MAX_VPNICONS && s_Icons[j].hLink != pLinks[i].hrasconn; j++);
        if (j < MAX_VPNICONS)
        {
            s_Icons[j].bSeen = TRUE;
            continue;
        }
        for (j = 0; j < MAX_VPNICONS && s_Icons[j].hLink; j++);
        if (j == MAX_VPNICONS)
            break;
        s_Icons[j].hLink = pLinks[i].hrasconn;
        s_Icons[j].bSeen = bChanged = TRUE;
        StringCchCopyW(s_Icons[j].szName, ARRAYSIZE(s_Icons[j].szName), pLinks[i].szEntryName);
        StringCchCopyW(s_Icons[j].szPhonebook, ARRAYSIZE(s_Icons[j].szPhonebook), pLinks[i].szPhonebook);
        nid.uID = j + 1;
        nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        nid.uCallbackMessage = WM_VPNICON;
        nid.hIcon = static_cast<HICON>(LoadImageW(netshell_hInstance, MAKEINTRESOURCEW(IDI_NET_VPN), IMAGE_ICON,
                                                  GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
        StringCchPrintfW(nid.szTip, ARRAYSIZE(nid.szTip), L"%ls\n%ls", s_Icons[j].szName,
                         VpnText(IDS_VPN_TIP).GetString());
        if (bTell)
        {
            nid.uFlags |= NIF_INFO;
            nid.dwInfoFlags = NIIF_INFO;
            StringCchCopyW(nid.szInfoTitle, ARRAYSIZE(nid.szInfoTitle),
                           VpnText(IDS_VPN_NOWCONNECTED, s_Icons[j].szName));
            StringCchCopyW(nid.szInfo, ARRAYSIZE(nid.szInfo), VpnText(IDS_VPN_CLICKHERE));
        }
        Shell_NotifyIconW(NIM_ADD, &nid);
        DestroyIcon(nid.hIcon);
    }
    for (j = 0; j < MAX_VPNICONS; j++)
    {
        if (!s_Icons[j].hLink || s_Icons[j].bSeen)
            continue;
        nid.uID = j + 1;
        nid.uFlags = 0;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        s_Icons[j].hLink = NULL;
        bChanged = TRUE;
    }
    free(pLinks);
    if (bChanged)
    {
        /* Also when a program has connected or the server has hung up */
        PIDLIST_ABSOLUTE pidl;
        if (SUCCEEDED(SHGetFolderLocation(NULL, CSIDL_CONNECTIONS, NULL, 0, &pidl)))
        {
            SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_IDLIST, pidl, NULL);
            CoTaskMemFree(pidl);
        }
    }
}

static void VpnIconMenu(HWND hwnd, const VPNICON *pIcon)
{
    HMENU hMenu = CreatePopupMenu();
    POINT pt;
    UINT uCmd;

    AppendMenuW(hMenu, MF_STRING, 1, VpnText(IDS_VPN_MENUSTATUS));
    AppendMenuW(hMenu, MF_STRING, 2, VpnText(IDS_VPN_DISCONNECT));
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_STRING, 3, VpnText(IDS_VPN_OPENFOLDER));
    SetMenuDefaultItem(hMenu, 1, FALSE);
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    uCmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, NULL);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(hMenu);
    if (uCmd == 1)
        RunRasPhone(NULL, L"-s", pIcon->szPhonebook, pIcon->szName);
    else if (uCmd == 2)
        RunRasPhone(NULL, L"-h", pIcon->szPhonebook, pIcon->szName);
    else if (uCmd == 3)
        ShellExecuteW(NULL, NULL, L"control", L"netconnections", NULL, SW_SHOWNORMAL);
}

static LRESULT CALLBACK VpnTrayProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    static UINT s_uTaskbarCreated;

    if (uMsg == WM_CREATE)
        s_uTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    else if (uMsg == s_uTaskbarCreated && s_uTaskbarCreated)
    {
        ZeroMemory(s_Icons, sizeof(s_Icons));
        UpdateVpnIcons(hwnd, FALSE);
    }
    else if (uMsg == WM_VPNICON && wParam >= 1 && wParam <= MAX_VPNICONS && s_Icons[wParam - 1].hLink)
    {
        VPNICON Icon = s_Icons[wParam - 1];     /* it may go while the menu is open */

        if (lParam == WM_LBUTTONUP || lParam == NIN_BALLOONUSERCLICK)
            RunRasPhone(NULL, L"-s", Icon.szPhonebook, Icon.szName);
        else if (lParam == WM_RBUTTONUP)
            VpnIconMenu(hwnd, &Icon);
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static DWORD WINAPI VpnTrayThread(LPVOID)
{
    WNDCLASSW wc = { 0, VpnTrayProc, 0, 0, netshell_hInstance, NULL, NULL, NULL, NULL, VPNTRAY_CLASS };
    HANDLE hEvent;
    HWND hwnd;
    MSG msg;

    RegisterClassW(&wc);
    hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, VPNTRAY_CLASS, NULL, WS_POPUP, 0, 0, 0, 0, NULL, NULL,
                           netshell_hInstance, NULL);
    hEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!hwnd || !hEvent ||
        RasConnectionNotificationW(static_cast<HRASCONN>(INVALID_HANDLE_VALUE), hEvent,
                                   RASCN_Connection | RASCN_Disconnection) != ERROR_SUCCESS)
        return 1;
    UpdateVpnIcons(hwnd, FALSE);
    for (;;)
    {
        if (MsgWaitForMultipleObjects(1, &hEvent, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0)
            UpdateVpnIcons(hwnd, TRUE);
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
                return 0;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

void StartVpnTray()
{
    static LONG s_lStarted;
    HANDLE hThread;

    /* Only for the desktop, not for every program that asks about connections */
    if (InterlockedExchange(&s_lStarted, 1) || FindWindowW(VPNTRAY_CLASS, NULL))
        return;
    hThread = CreateThread(NULL, 0, VpnTrayThread, NULL, 0, NULL);
    if (hThread)
        CloseHandle(hThread);
}
