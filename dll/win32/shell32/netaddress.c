/*
 * PROJECT:     PawOS shell32
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The network address control (window class "msctls_netaddress")
 * NOTE:        Written from the public documentation of InitNetworkAddressControl.
 *              Every program built with a newer MFC asks for it when it starts.
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winerror.h>
#include <wine/debug.h>

WINE_DEFAULT_DEBUG_CHANNEL(shell);

#define NCM_GETADDRESS      (WM_USER + 1)
#define NCM_SETALLOWTYPE    (WM_USER + 2)
#define NCM_GETALLOWTYPE    (WM_USER + 3)
#define NCM_DISPLAYERRORTIP (WM_USER + 4)

typedef struct
{
    PVOID pAddrInfo;        /* NET_ADDRESS_INFO */
    USHORT PortNumber;
    BYTE PrefixLength;
} NETADDRESS;

typedef DWORD (WINAPI *PARSENETWORKSTRING)(const WCHAR *, DWORD, PVOID, USHORT *, BYTE *);

static WNDPROC s_pEditProc;
static int s_cbEditExtra;

static LRESULT NetAddress_Get(HWND hWnd, NETADDRESS *pAddress)
{
    WCHAR szText[300];
    HMODULE hModule;
    PARSENETWORKSTRING pParse;
    HRESULT hr = E_NOTIMPL;

    if (!pAddress)
        return E_INVALIDARG;

    if (!GetWindowTextW(hWnd, szText, ARRAYSIZE(szText)))
        return S_FALSE; /* Nothing was typed */

    hModule = LoadLibraryW(L"iphlpapi.dll");
    if (hModule)
    {
        pParse = (PARSENETWORKSTRING)GetProcAddress(hModule, "ParseNetworkString");
        if (pParse)
        {
            hr = HRESULT_FROM_WIN32(pParse(szText,
                                           (DWORD)GetWindowLongPtrW(hWnd, s_cbEditExtra),
                                           pAddress->pAddrInfo,
                                           &pAddress->PortNumber,
                                           &pAddress->PrefixLength));
        }
        FreeLibrary(hModule);
    }
    return hr;
}

static LRESULT CALLBACK NetAddress_WndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case NCM_GETADDRESS:
            return NetAddress_Get(hWnd, (NETADDRESS *)lParam);

        case NCM_SETALLOWTYPE:
            SetWindowLongPtrW(hWnd, s_cbEditExtra, wParam);
            return S_OK;

        case NCM_GETALLOWTYPE:
            return GetWindowLongPtrW(hWnd, s_cbEditExtra);

        case NCM_DISPLAYERRORTIP:
            MessageBeep(MB_ICONWARNING);
            return S_OK;
    }

    return CallWindowProcW(s_pEditProc, hWnd, uMsg, wParam, lParam);
}

/*************************************************************************
 *  InitNetworkAddressControl [SHELL32.@]
 */
BOOL WINAPI InitNetworkAddressControl(VOID)
{
    WNDCLASSEXW wc = { sizeof(wc) };

    TRACE("()\n");

    if (!GetClassInfoExW(NULL, L"Edit", &wc))
        return FALSE;

    s_pEditProc = wc.lpfnWndProc;
    s_cbEditExtra = wc.cbWndExtra;

    wc.style |= CS_GLOBALCLASS;
    wc.cbWndExtra += sizeof(LONG_PTR);
    wc.lpfnWndProc = NetAddress_WndProc;
    wc.hInstance = GetModuleHandleW(L"shell32.dll");
    wc.lpszClassName = L"msctls_netaddress";

    return RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}
