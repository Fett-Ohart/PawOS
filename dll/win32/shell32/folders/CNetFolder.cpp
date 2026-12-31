/*
 *    Network Places (Neighbourhood) folder
 *
 *    Copyright 1997                Marcus Meissner
 *    Copyright 1998, 1999, 2002    Juergen Schmied
 *    Copyright 2003              Mike McCormack for Codeweavers
 *    Copyright 2009              Andrew Hill
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <precomp.h>

WINE_DEFAULT_DEBUG_CHANNEL (shell);

/*
 * What an item holds is its whole name: \\server or \\server\share. My Network Places shows the servers, a server
 * (the same class again, with m_szServer set) shows what it shares, and behind a share the file system takes over.
 */
LPITEMIDLIST ILCreateFromNetworkPlaceW(LPCWSTR lpNetworkPlace)
{
    int cbData = sizeof(WORD) + sizeof(WCHAR) * (wcslen(lpNetworkPlace)+1);
    LPITEMIDLIST pidl = (LPITEMIDLIST)SHAlloc(cbData + sizeof(WORD));
    if (!pidl)
        return NULL;

    pidl->mkid.cb = cbData;
    wcscpy((WCHAR*)&pidl->mkid.abID[0], lpNetworkPlace);
    *(WORD*)((char*)pidl + cbData) = 0;

    return pidl;
}

/* The name in an item, NULL if it isn't one of ours */
static LPCWSTR NetPlaceName(LPCITEMIDLIST pidl)
{
    if (!pidl || pidl->mkid.cb < sizeof(WORD) + 4 * sizeof(WCHAR))
        return NULL;
    LPCWSTR pszName = (LPCWSTR)pidl->mkid.abID;
    SIZE_T cch = (pidl->mkid.cb - sizeof(WORD)) / sizeof(WCHAR);
    if (pszName[0] != L'\\' || pszName[1] != L'\\' || pszName[cch - 1])
        return NULL;
    return pszName;
}

/* The share in \\server\share, NULL if it's only a server */
static LPCWSTR NetPlaceShare(LPCWSTR pszName)
{
    LPCWSTR pszShare = wcschr(pszName + 2, L'\\');
    return pszShare && pszShare[1] ? pszShare + 1 : NULL;
}

static BOOL NeedsLogin(DWORD dwError)
{
    return dwError == ERROR_ACCESS_DENIED || dwError == ERROR_LOGON_FAILURE || dwError == ERROR_INVALID_PASSWORD ||
           dwError == ERROR_BAD_USERNAME || dwError == ERROR_NO_SUCH_USER || dwError == ERROR_ACCOUNT_RESTRICTION;
}

/* Knocks. With a window it may ask for a name and password. */
static DWORD ConnectNetPlace(HWND hwnd, LPCWSTR pszName)
{
    WCHAR szName[MAX_PATH];
    NETRESOURCEW Resource = { 0 };

    if (FAILED(StringCchCopyW(szName, _countof(szName), pszName)))
        return ERROR_BAD_NET_NAME;
    Resource.dwType = NetPlaceShare(szName) ? RESOURCETYPE_DISK : RESOURCETYPE_ANY;
    Resource.lpRemoteName = szName;
    return WNetAddConnection3W(hwnd, &Resource, NULL, NULL, hwnd ? CONNECT_INTERACTIVE : 0);
}

static void ShowNetError(HWND hwnd, LPCWSTR pszPath, DWORD dwError)
{
    WCHAR szReason[512];

    if (dwError == ERROR_CANCELLED || dwError == WN_CANCEL)
        return;
    if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, dwError, 0,
                        szReason, _countof(szReason), NULL))
    {
        StringCchPrintfW(szReason, _countof(szReason), L"%lu", dwError);
    }
    ShellMessageBoxW(shell32_hInstance, hwnd, MAKEINTRESOURCEW(IDS_PAWNET_FAILED), NULL,
                     MB_OK | MB_ICONWARNING, pszPath, szReason);
}

/*
 * A folder on another computer didn't open: asks for a name and password if
 * that is what's missing, and otherwise says what went wrong.
 * S_OK: worth another try.
 */
HRESULT NetPlaceFailed(HWND hwnd, LPCWSTR pszPath, HRESULT hrError)
{
    WCHAR szRoot[MAX_PATH], szRemote[MAX_PATH];
    DWORD cchRemote = _countof(szRemote), dwError = HRESULT_CODE(hrError);

    if (HRESULT_FACILITY(hrError) != FACILITY_WIN32 ||
        FAILED(StringCchCopyW(szRoot, _countof(szRoot), pszPath)) || !PathStripToRootW(szRoot))
    {
        return hrError;
    }
    if (!PathIsUNCW(szRoot))
    {
        szRoot[2] = UNICODE_NULL;
        if (WNetGetConnectionW(szRoot, szRemote, &cchRemote) != WN_SUCCESS)
            return hrError;
        StringCchCopyW(szRoot, _countof(szRoot), szRemote);
    }

    if (NeedsLogin(dwError))
    {
        /* Already in, only this folder is off limits? Then asking won't help */
        if (ConnectNetPlace(NULL, szRoot) != WN_SUCCESS)
        {
            dwError = ConnectNetPlace(hwnd, szRoot);
            if (dwError == WN_SUCCESS)
                return S_OK;
        }
    }
    ShowNetError(hwnd, pszPath, dwError);
    return HRESULT_FROM_WIN32(dwError);
}

/***********************************************************************
*   IShellFolder implementation
*/

HRESULT CNetFolderExtractIcon_CreateInstance(LPCITEMIDLIST pidl, REFIID riid, LPVOID * ppvOut)
{
    CComPtr<IDefaultExtractIconInit> initIcon;
    HRESULT hr = SHCreateDefaultExtractIcon(IID_PPV_ARG(IDefaultExtractIconInit, &initIcon));
    if (FAILED_UNEXPECTEDLY(hr))
        return hr;

    LPCWSTR pszName = NetPlaceName(pidl);
    BOOL bServer = pszName && !NetPlaceShare(pszName);
    initIcon->SetNormalIcon(swShell32Name, bServer ? -IDI_SHELL_MY_COMPUTER : -IDI_SHELL_NETWORK_FOLDER);

    return initIcon->QueryInterface(riid, ppvOut);
}

/* A share can get a drive letter from its menu */
HRESULT CALLBACK NetFolderMenuCallback(IShellFolder *psf,
                                       HWND         hwnd,
                                       IDataObject  *pdtobj,
                                       UINT         uMsg,
                                       WPARAM       wParam,
                                       LPARAM       lParam)
{
    enum { CMDID_MAPDRIVE = 0 };

    if (uMsg != DFM_MERGECONTEXTMENU && !(uMsg == DFM_INVOKECOMMAND && wParam == CMDID_MAPDRIVE))
        return SHELL32_DefaultContextMenuCallBack(psf, pdtobj, uMsg);

    CDataObjectHIDA pCIDA(pdtobj);
    if (FAILED(pCIDA.hr()) || pCIDA->cidl != 1)
        return uMsg == DFM_MERGECONTEXTMENU ? S_OK : E_FAIL;
    LPCWSTR pszName = NetPlaceName(HIDA_GetPIDLItem(pCIDA, 0));
    if (!pszName || !NetPlaceShare(pszName))
        return uMsg == DFM_MERGECONTEXTMENU ? S_OK : E_FAIL;

    if (uMsg == DFM_INVOKECOMMAND)
        return SHStartNetConnectionDialogW(hwnd, pszName, RESOURCETYPE_DISK);

    QCMINFO *pqcminfo = (QCMINFO *)lParam;
    UINT idCmd = pqcminfo->idCmdFirst + CMDID_MAPDRIVE;
    _InsertMenuItemW(pqcminfo->hmenu, pqcminfo->indexMenu++, TRUE, 0, MFT_SEPARATOR, NULL, 0);
    _InsertMenuItemW(pqcminfo->hmenu, pqcminfo->indexMenu++, TRUE, idCmd, MFT_STRING,
                     MAKEINTRESOURCEW(IDS_PAWNET_MAP), MFS_ENABLED);
    pqcminfo->idCmdFirst = idCmd + 2; /* one for the separator, see CDrivesFolder.cpp */
    return S_OK;
}

class CNetFolderEnum :
    public CEnumIDListBase
{
    public:
        CNetFolderEnum();
        ~CNetFolderEnum();
        HRESULT WINAPI Initialize(HWND hwndOwner, DWORD dwFlags, LPCWSTR pszServer);
        DWORD EnumerateRec(LPNETRESOURCEW lpNet);

        BEGIN_COM_MAP(CNetFolderEnum)
        COM_INTERFACE_ENTRY_IID(IID_IEnumIDList, IEnumIDList)
        END_COM_MAP()
};

static shvheader NetworkPlacesSFHeader[] = {
    {IDS_SHV_COLUMN_NAME, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT, LVCFMT_LEFT, 15},
    {IDS_SHV_COLUMN_CATEGORY, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT, LVCFMT_LEFT, 10},
    {IDS_SHV_COLUMN_WORKGROUP, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT, LVCFMT_LEFT, 15},
    {IDS_SHV_COLUMN_NETLOCATION, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT, LVCFMT_LEFT, 15}
};

#define COLUMN_NAME          0
#define COLUMN_CATEGORY      1
#define COLUMN_WORKGROUP     2
#define COLUMN_NETLOCATION   3

#define NETWORKPLACESSHELLVIEWCOLUMNS 4

CNetFolderEnum::CNetFolderEnum()
{
}

CNetFolderEnum::~CNetFolderEnum()
{
}

HRESULT WINAPI CNetFolderEnum::Initialize(HWND hwndOwner, DWORD dwFlags, LPCWSTR pszServer)
{
    TRACE("(%p)->(flags=0x%08x, %s)\n", this, dwFlags, debugstr_w(pszServer));

    if (!(dwFlags & SHCONTF_FOLDERS))
        return S_OK;

    if (!pszServer[0])
    {
        EnumerateRec(NULL); // An empty network is an empty folder, not an error
        return S_OK;
    }

    WCHAR szServer[MAX_PATH];
    StringCchCopyW(szServer, _countof(szServer), pszServer);
    NETRESOURCEW Server = { RESOURCE_GLOBALNET, RESOURCETYPE_DISK, RESOURCEDISPLAYTYPE_SERVER,
                            RESOURCEUSAGE_CONTAINER, NULL, szServer };
    DWORD dwError = EnumerateRec(&Server);
    if (NeedsLogin(dwError) && hwndOwner)
    {
        dwError = ConnectNetPlace(hwndOwner, szServer);
        if (dwError == WN_SUCCESS)
            dwError = EnumerateRec(&Server);
    }
    if (dwError != WN_SUCCESS && hwndOwner)
        ShowNetError(hwndOwner, szServer, dwError);
    return HRESULT_FROM_WIN32(dwError);
}

/* The whole network: finds the servers. A server: finds what it shares. */
DWORD CNetFolderEnum::EnumerateRec(LPNETRESOURCEW lpNet)
{
    HANDLE hEnum;
    DWORD dSize = 0x4000;

    DWORD dRet = WNetOpenEnumW(RESOURCE_GLOBALNET, RESOURCETYPE_DISK, 0, lpNet, &hEnum);
    if (dRet != WN_SUCCESS)
    {
        TRACE("WNetOpenEnum() failed: %u\n", dRet);
        return dRet;
    }

    LPNETRESOURCEW lpRes = (LPNETRESOURCEW)SHAlloc(dSize);
    if (!lpRes)
    {
        WNetCloseEnum(hEnum);
        return ERROR_OUTOFMEMORY;
    }

    for (;;)
    {
        DWORD dBytes = dSize, dCount = (DWORD)-1;

        dRet = WNetEnumResourceW(hEnum, &dCount, lpRes, &dBytes);
        if (dRet != WN_SUCCESS)
            break;
        for (LPNETRESOURCEW lpCur = lpRes; dCount; dCount--, lpCur++)
        {
            TRACE("lpRemoteName: %S\n", lpCur->lpRemoteName);

            if ((lpCur->dwUsage & RESOURCEUSAGE_CONTAINER) && lpCur->dwDisplayType != RESOURCEDISPLAYTYPE_SERVER)
            {
                EnumerateRec(lpCur); // A provider or a workgroup
                continue;
            }
            LPITEMIDLIST pidl = lpCur->lpRemoteName ? ILCreateFromNetworkPlaceW(lpCur->lpRemoteName) : NULL;
            if (pidl)
                AddToEnumList(pidl);
        }
    }

    SHFree(lpRes);
    WNetCloseEnum(hEnum);
    return dRet == WN_NO_MORE_ENTRIES ? WN_SUCCESS : dRet;
}

/**************************************************************************
 * CNetFolder background context menu
 */
static HRESULT CALLBACK CNetFolderBackgroundMenuCB(IShellFolder *psf, HWND hwnd, IDataObject *pdtobj,
                                                   UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    enum { IDC_PROPERTIES };
    if (uMsg == DFM_INVOKECOMMAND && wParam == IDC_PROPERTIES)
    {
        return SHELL_ExecuteControlPanelCPL(hwnd, L"ncpa.cpl") ? S_OK : E_FAIL;
    }
    else if (uMsg == DFM_MERGECONTEXTMENU) // TODO: DFM_MERGECONTEXTMENU_BOTTOM
    {
        QCMINFO *pqcminfo = (QCMINFO*)lParam;
        HMENU hpopup = CreatePopupMenu();
        _InsertMenuItemW(hpopup, 0, TRUE, IDC_PROPERTIES, MFT_STRING, MAKEINTRESOURCEW(IDS_PROPERTIES), MFS_ENABLED);
        pqcminfo->idCmdFirst = Shell_MergeMenus(pqcminfo->hmenu, hpopup, pqcminfo->indexMenu, pqcminfo->idCmdFirst, pqcminfo->idCmdLast, MM_ADDSEPARATOR);
        DestroyMenu(hpopup);
        return S_OK;
    }
    return SHELL32_DefaultContextMenuCallBack(psf, pdtobj, uMsg);
}

/**************************************************************************
 * CNetFolder
 */

CNetFolder::CNetFolder()
{
    pidlRoot = NULL;
    m_szServer[0] = UNICODE_NULL;
}

CNetFolder::~CNetFolder()
{
    if (pidlRoot)
        SHFree(pidlRoot);
}

/**************************************************************************
*    CNetFolder::ParseDisplayName
*/
HRESULT WINAPI CNetFolder::ParseDisplayName(HWND hwndOwner, LPBC pbcReserved, LPOLESTR lpszDisplayName,
        DWORD *pchEaten, PIDLIST_RELATIVE *ppidl, DWORD *pdwAttributes)
{
    WCHAR szName[MAX_PATH];
    LPWSTR pszRest = NULL;

    TRACE("(%p)->(HWND=%p,%p,%s,%p,pidl=%p,%p)\n", this, hwndOwner, pbcReserved, debugstr_w(lpszDisplayName),
          pchEaten, ppidl, pdwAttributes);

    if (!ppidl)
        return E_INVALIDARG;
    *ppidl = NULL;
    if (pchEaten)
        *pchEaten = 0;        /* strange but like the original */
    if (!lpszDisplayName || !*lpszDisplayName)
        return E_INVALIDARG;

    /* The whole name of the server or of the share. Longer paths go on in the file system. */
    if (m_szServer[0] && !PathIsUNCW(lpszDisplayName))
    {
        if (FAILED(StringCchPrintfW(szName, _countof(szName), L"%s\\%s", m_szServer, lpszDisplayName)))
            return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    }
    else
    {
        if (!PathIsUNCW(lpszDisplayName) || lpszDisplayName[2] == L'?' || lpszDisplayName[2] == L'.')
            return E_INVALIDARG;
        if (FAILED(StringCchCopyW(szName, _countof(szName), lpszDisplayName)))
            return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    }

    WCHAR szServer[MAX_PATH];
    LPWSTR pszShare = wcschr(szName + 2, L'\\');
    StringCchCopyNW(szServer, _countof(szServer), szName, pszShare ? pszShare - szName : _countof(szServer) - 1);
    if (!szServer[2])
        return E_INVALIDARG;
    if (pszShare && !pszShare[1])
    {
        *pszShare = UNICODE_NULL;
        pszShare = NULL;
    }
    if (pszShare)
    {
        LPWSTR pszEnd = wcschr(pszShare + 1, L'\\');
        if (pszEnd)
        {
            *pszEnd = UNICODE_NULL;
            if (pszEnd[1])
                pszRest = pszEnd + 1;
        }
    }

    /* Is there somebody? When the caller vouches for the name, nobody has to knock. */
    if (SHIsFileSysBindCtx(pbcReserved, NULL) != S_OK)
    {
        DWORD dwError = ERROR_SUCCESS;
        if (pszShare)
        {
            if (GetFileAttributesW(szName) == INVALID_FILE_ATTRIBUTES)
            {
                dwError = GetLastError();
                if (NeedsLogin(dwError) && hwndOwner)
                    dwError = ConnectNetPlace(hwndOwner, szName);
                if (NeedsLogin(dwError) && !pszRest) // It's there, and asks when it opens
                    dwError = ERROR_SUCCESS;
            }
        }
        else
        {
            dwError = ConnectNetPlace(NULL, szName);
            if (NeedsLogin(dwError)) // Somebody is there, the folder asks for the password when it opens
                dwError = ERROR_SUCCESS;
        }
        if (dwError != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(dwError);
    }

    CComHeapPtr<ITEMIDLIST> pidlServer, pidlShare, pidlRest;
    if (!m_szServer[0] || !pszShare)
    {
        pidlServer.Attach(ILCreateFromNetworkPlaceW(szServer));
        if (!pidlServer)
            return E_OUTOFMEMORY;
    }
    if (pszShare)
    {
        pidlShare.Attach(ILCreateFromNetworkPlaceW(szName));
        if (!pidlShare)
            return E_OUTOFMEMORY;
    }
    if (pszRest)
    {
        CComPtr<IShellFolder> psfShare;
        HRESULT hr = BindToShare(pidlShare, pidlServer, IID_PPV_ARG(IShellFolder, &psfShare));
        if (FAILED(hr))
            return hr;
        hr = psfShare->ParseDisplayName(hwndOwner, pbcReserved, pszRest, NULL, &pidlRest, pdwAttributes);
        if (FAILED(hr))
            return hr;
    }
    else if (pdwAttributes && *pdwAttributes)
    {
        PCUITEMID_CHILD pidlLast = pidlShare ? pidlShare : pidlServer;
        GetAttributesOf(1, &pidlLast, pdwAttributes);
    }

    /* ILCombine copes with parts that aren't there */
    CComHeapPtr<ITEMIDLIST> pidlTwo(ILCombine(pidlServer, pidlShare));
    if (pidlTwo)
        *ppidl = ILCombine(pidlTwo, pidlRest);
    return *ppidl ? S_OK : E_OUTOFMEMORY;
}

/**************************************************************************
*        CNetFolder::EnumObjects
*/
HRESULT WINAPI CNetFolder::EnumObjects(HWND hwndOwner, DWORD dwFlags, LPENUMIDLIST *ppEnumIDList)
{
    return ShellObjectCreatorInit<CNetFolderEnum>(hwndOwner, dwFlags, (LPCWSTR)m_szServer, IID_PPV_ARG(IEnumIDList, ppEnumIDList));
}

/**************************************************************************
*        CNetFolder::BindToObject
*/
HRESULT WINAPI CNetFolder::BindToObject(PCUIDLIST_RELATIVE pidl, LPBC pbcReserved, REFIID riid, LPVOID *ppvOut)
{
    LPCWSTR pszName = NetPlaceName(pidl);
    if (!pszName)
        return E_INVALIDARG;
    if (NetPlaceShare(pszName))
        return BindToShare(pidl, NULL, riid, ppvOut);

    /* A server: this class once more */
    CComHeapPtr<ITEMIDLIST> pidlFirst(ILCloneFirst(pidl));
    CComHeapPtr<ITEMIDLIST> pidlServer(ILCombine(pidlRoot, pidlFirst));
    if (!pidlServer)
        return E_OUTOFMEMORY;
    CComPtr<CNetFolder> pServer;
    HRESULT hr = ShellObjectCreator(pServer);
    if (FAILED_UNEXPECTEDLY(hr))
        return hr;
    hr = pServer->InitializeServer(pidlServer, pszName);
    if (FAILED(hr))
        return hr;
    if (_ILIsPidlSimple(pidl))
        return pServer->QueryInterface(riid, ppvOut);
    return pServer->BindToObject(ILGetNext(pidl), pbcReserved, riid, ppvOut);
}

/* The file system folder behind a share. pidlBefore: what stands between this folder and the item, or NULL. */
HRESULT CNetFolder::BindToShare(PCUIDLIST_RELATIVE pidl, PCUIDLIST_RELATIVE pidlBefore, REFIID riid, LPVOID *ppvOut)
{
    PERSIST_FOLDER_TARGET_INFO pfti = {0};
    CComHeapPtr<ITEMIDLIST> pidlParent(ILCombine(pidlRoot, pidlBefore));

    if (!pidlParent)
        return E_OUTOFMEMORY;
    pfti.dwAttributes = -1;
    pfti.csidl = -1;
    StringCchCopyW(pfti.szTargetParsingName, MAX_PATH, NetPlaceName(pidl));
    return SHELL32_BindToSF(pidlParent, &pfti, pidl, &CLSID_ShellFSFolder, riid, ppvOut);
}

HRESULT CNetFolder::InitializeServer(PCIDLIST_ABSOLUTE pidl, LPCWSTR pszServer)
{
    HRESULT hr = StringCchCopyW(m_szServer, _countof(m_szServer), pszServer);
    return FAILED(hr) ? hr : Initialize(pidl);
}

/**************************************************************************
*    CNetFolder::BindToStorage
*/
HRESULT WINAPI CNetFolder::BindToStorage(PCUIDLIST_RELATIVE pidl, LPBC pbcReserved, REFIID riid, LPVOID *ppvOut)
{
    FIXME("(%p)->(pidl=%p,%p,%s,%p) stub\n", this,
          pidl, pbcReserved, shdebugstr_guid (&riid), ppvOut);

    *ppvOut = NULL;
    return E_NOTIMPL;
}

/**************************************************************************
*     CNetFolder::CompareIDs
*/

HRESULT WINAPI CNetFolder::CompareIDs(LPARAM lParam, PCUIDLIST_RELATIVE pidl1, PCUIDLIST_RELATIVE pidl2)
{
    LPCWSTR pszName1 = NetPlaceName(pidl1), pszName2 = NetPlaceName(pidl2);

    if (!pszName1 || !pszName2)
        return E_INVALIDARG;
    int iOrder = StrCmpLogicalW(pszName1, pszName2);
    if (iOrder == 0)
        return SHELL32_CompareChildren(this, lParam, pidl1, pidl2);
    return MAKE_COMPARE_HRESULT(iOrder);
}

/**************************************************************************
*    CNetFolder::CreateViewObject
*/
HRESULT WINAPI CNetFolder::CreateViewObject(HWND hwndOwner, REFIID riid, LPVOID *ppvOut)
{
    CComPtr<IShellView> pShellView;
    HRESULT hr = E_INVALIDARG;

    TRACE("(%p)->(hwnd=%p,%s,%p)\n", this,
          hwndOwner, shdebugstr_guid (&riid), ppvOut);

    if (!ppvOut)
        return hr;

    *ppvOut = NULL;

    if (IsEqualIID(riid, IID_IDropTarget))
    {
        WARN("IDropTarget not implemented\n");
        hr = E_NOTIMPL;
    }
    else if (IsEqualIID(riid, IID_IContextMenu))
    {
        hr = CDefFolderMenu_Create2(pidlRoot, hwndOwner, 0, NULL, this, CNetFolderBackgroundMenuCB,
                                    0, NULL, (IContextMenu**)ppvOut);
    }
    else if (IsEqualIID(riid, IID_IShellView))
    {
            SFV_CREATE sfvparams = {sizeof(SFV_CREATE), this};
            hr = SHCreateShellFolderView(&sfvparams, (IShellView**)ppvOut);
    }
    TRACE("-- (%p)->(interface=%p)\n", this, ppvOut);
    return hr;
}

/**************************************************************************
*  CNetFolder::GetAttributesOf
*/
HRESULT WINAPI CNetFolder::GetAttributesOf(UINT cidl, PCUITEMID_CHILD_ARRAY apidl, DWORD *rgfInOut)
{
    static const DWORD dwNethoodAttributes =
        SFGAO_STORAGE | SFGAO_HASPROPSHEET | SFGAO_STORAGEANCESTOR |
        SFGAO_FILESYSANCESTOR | SFGAO_FOLDER | SFGAO_FILESYSTEM | SFGAO_HASSUBFOLDER | SFGAO_CANRENAME | SFGAO_CANDELETE;
    HRESULT hr = S_OK;

    TRACE("(%p)->(cidl=%d apidl=%p mask=%p (0x%08x))\n", this,
          cidl, apidl, rgfInOut, rgfInOut ? *rgfInOut : 0);

    if (!rgfInOut)
        return E_INVALIDARG;
    if (cidl && !apidl)
        return E_INVALIDARG;

    if (*rgfInOut == 0)
        *rgfInOut = ~0;

    if(cidl == 0)
        *rgfInOut = dwNethoodAttributes;
    else
    {
        for (UINT i = 0; i < cidl; ++i)
        {
            LPCWSTR pszName = NetPlaceName(apidl[i]);
            if (!pszName)
                return E_INVALIDARG;
            *rgfInOut &= SFGAO_CANLINK | SFGAO_FOLDER | SFGAO_HASSUBFOLDER | SFGAO_FILESYSANCESTOR |
                         (NetPlaceShare(pszName) ? SFGAO_FILESYSTEM | SFGAO_STORAGE | SFGAO_STORAGEANCESTOR : 0);
        }
    }

    /* make sure SFGAO_VALIDATE is cleared, some apps depend on that */
    *rgfInOut &= ~SFGAO_VALIDATE;

    TRACE("-- result=0x%08x\n", *rgfInOut);
    return hr;
}

/**************************************************************************
*    CNetFolder::GetUIObjectOf
*
* PARAMETERS
*  hwndOwner [in]  Parent window for any output
*  cidl      [in]  array size
*  apidl     [in]  simple pidl array
*  riid      [in]  Requested Interface
*  prgfInOut [   ] reserved
*  ppvObject [out] Resulting Interface
*
*/
HRESULT WINAPI CNetFolder::GetUIObjectOf(HWND hwndOwner, UINT cidl, PCUITEMID_CHILD_ARRAY apidl, REFIID riid,
        UINT * prgfInOut, LPVOID * ppvOut)
{
    LPVOID pObj = NULL;
    HRESULT hr = E_INVALIDARG;

    TRACE("(%p)->(%p,%u,apidl=%p,%s,%p,%p)\n", this,
          hwndOwner, cidl, apidl, shdebugstr_guid (&riid), prgfInOut, ppvOut);

    if (!ppvOut)
        return hr;

    *ppvOut = NULL;

    if (IsEqualIID(riid, IID_IContextMenu) && (cidl >= 1))
    {
        CRegKeyHandleArray keys;
        IContextMenu * pCm = NULL;
        AddClassKeyToArray(L"Folder", keys, keys);
        hr = CDefFolderMenu_Create2(pidlRoot, hwndOwner, cidl, apidl, this, NetFolderMenuCallback, keys, keys, &pCm);
        pObj = pCm;
    }
    else if (IsEqualIID(riid, IID_IDataObject) && (cidl >= 1))
    {
        IDataObject * pDo = NULL;
        hr = IDataObject_Constructor (hwndOwner, pidlRoot, apidl, cidl, TRUE, &pDo);
        pObj = pDo;
    }
    else if ((IsEqualIID(riid, IID_IExtractIconA) || IsEqualIID(riid, IID_IExtractIconW)) && (cidl == 1))
    {
        hr = CNetFolderExtractIcon_CreateInstance(apidl[0], riid, &pObj);
    }
    else if (IsEqualIID(riid, IID_IDropTarget) && (cidl >= 1))
    {
        IDropTarget * pDt = NULL;
        hr = this->QueryInterface(IID_PPV_ARG(IDropTarget, &pDt));
        pObj = pDt;
    }
    else
        hr = E_NOINTERFACE;

    if (SUCCEEDED(hr) && !pObj)
        hr = E_OUTOFMEMORY;

    *ppvOut = pObj;
    TRACE("(%p)->hr=0x%08x\n", this, hr);
    return hr;
}

/**************************************************************************
*    CNetFolder::GetDisplayNameOf
*
*/
HRESULT WINAPI CNetFolder::GetDisplayNameOf(PCUITEMID_CHILD pidl, DWORD dwFlags, LPSTRRET strRet)
{
    if (!strRet || !pidl)
        return E_INVALIDARG;

    if (!pidl->mkid.cb) // The folder itself
        return m_szServer[0] ? SHSetStrRet(strRet, m_szServer) : E_INVALIDARG;

    LPCWSTR pszName = NetPlaceName(pidl);
    if (!pszName)
        return E_INVALIDARG;
    if (dwFlags & (SHGDN_FORPARSING | SHGDN_FORADDRESSBAR))
    {
        if ((dwFlags & SHGDN_INFOLDER) && NetPlaceShare(pszName))
            return SHSetStrRet(strRet, NetPlaceShare(pszName));
        return SHSetStrRet(strRet, pszName);
    }

    LPCWSTR pszShare = NetPlaceShare(pszName);
    if (!pszShare)
        return SHSetStrRet(strRet, pszName + 2);
    if (dwFlags & SHGDN_INFOLDER)
        return SHSetStrRet(strRet, pszShare);

    /* "Movies on SERVER", as in XP */
    WCHAR szFormat[64], szServer[MAX_PATH], szText[2 * MAX_PATH];
    StringCchCopyNW(szServer, _countof(szServer), pszName + 2, pszShare - pszName - 3);
    LoadStringW(shell32_hInstance, IDS_PAWNET_ON, szFormat, _countof(szFormat));
    StringCchPrintfW(szText, _countof(szText), szFormat, pszShare, szServer);
    return SHSetStrRet(strRet, szText);
}

/**************************************************************************
*  CNetFolder::SetNameOf
*  Changes the name of a file object or subfolder, possibly changing its item
*  identifier in the process.
*
* PARAMETERS
*  hwndOwner [in]  Owner window for output
*  pidl      [in]  simple pidl of item to change
*  lpszName  [in]  the items new display name
*  dwFlags   [in]  SHGNO formatting flags
*  ppidlOut  [out] simple pidl returned
*/
HRESULT WINAPI CNetFolder::SetNameOf(HWND hwndOwner, PCUITEMID_CHILD pidl,    /*simple pidl */
                                     LPCOLESTR lpName, DWORD dwFlags, PITEMID_CHILD *pPidlOut)
{
    FIXME("(%p)->(%p,pidl=%p,%s,%u,%p)\n", this,
          hwndOwner, pidl, debugstr_w (lpName), dwFlags, pPidlOut);
    return E_FAIL;
}

HRESULT WINAPI CNetFolder::GetDefaultSearchGUID(GUID *pguid)
{
    FIXME("(%p)\n", this);
    return E_NOTIMPL;
}

HRESULT WINAPI CNetFolder::EnumSearches(IEnumExtraSearch ** ppenum)
{
    FIXME("(%p)\n", this);
    return E_NOTIMPL;
}

HRESULT WINAPI CNetFolder::GetDefaultColumn (DWORD dwRes, ULONG *pSort, ULONG *pDisplay)
{
    TRACE("(%p)\n", this);
    return E_NOTIMPL; // Not required when column 0 is our default.
}

HRESULT WINAPI CNetFolder::GetDefaultColumnState(UINT iColumn, SHCOLSTATEF *pcsFlags)
{
    TRACE("(%p)\n", this);

    if (!pcsFlags || iColumn >= NETWORKPLACESSHELLVIEWCOLUMNS)
        return E_INVALIDARG;
    *pcsFlags = NetworkPlacesSFHeader[iColumn].colstate;
    return S_OK;
}

HRESULT WINAPI CNetFolder::GetDetailsEx(PCUITEMID_CHILD pidl, const SHCOLUMNID *pscid, VARIANT *pv)
{
    FIXME("(%p)\n", this);
    return E_NOTIMPL;
}

HRESULT WINAPI CNetFolder::GetDetailsOf(PCUITEMID_CHILD pidl, UINT iColumn, SHELLDETAILS *psd)
{
    if (iColumn >= NETWORKPLACESSHELLVIEWCOLUMNS)
        return E_FAIL;

    psd->fmt = NetworkPlacesSFHeader[iColumn].fmt;
    psd->cxChar = NetworkPlacesSFHeader[iColumn].cxChar;
    if (pidl == NULL)
        return SHSetStrRet(&psd->str, NetworkPlacesSFHeader[iColumn].colnameid);

    if (iColumn == COLUMN_NAME)
        return GetDisplayNameOf(pidl, SHGDN_INFOLDER, &psd->str);
    if (iColumn == COLUMN_NETLOCATION && NetPlaceName(pidl))
        return SHSetStrRet(&psd->str, NetPlaceName(pidl));
    return SHSetStrRet(&psd->str, L"");
}

HRESULT WINAPI CNetFolder::MapColumnToSCID(UINT column, SHCOLUMNID *pscid)
{
    FIXME("(%p)\n", this);

    return E_NOTIMPL;
}

/************************************************************************
 *    CNetFolder::GetClassID
 */
HRESULT WINAPI CNetFolder::GetClassID(CLSID *lpClassId)
{
    TRACE("(%p)\n", this);

    if (!lpClassId)
        return E_POINTER;

    *lpClassId = CLSID_NetworkPlaces;

    return S_OK;
}

/************************************************************************
 *    CNetFolder::Initialize
 *
 * NOTES: it makes no sense to change the pidl
 */
HRESULT WINAPI CNetFolder::Initialize(PCIDLIST_ABSOLUTE pidl)
{
    if (pidlRoot)
        SHFree((LPVOID)pidlRoot);

    pidlRoot = ILClone(pidl);
    return S_OK;
}

/**************************************************************************
 *    CNetFolder::GetCurFolder
 */
HRESULT WINAPI CNetFolder::GetCurFolder(PIDLIST_ABSOLUTE *pidl)
{
    TRACE("(%p)->(%p)\n", this, pidl);

    if (!pidl)
        return E_POINTER;

    *pidl = ILClone(pidlRoot);

    return S_OK;
}
