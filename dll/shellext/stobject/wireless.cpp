/*
 * PROJECT:     ReactOS system libraries
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Wireless network notification icon handler
 * COPYRIGHT:   Copyright 2026 The ReactOS Project
 */

#include "precomp.h"

#include <wlanapi.h>
#include <shlwapi.h>
#include <winioctl.h>
#include <iphlpapi.h>
#include <reactos/pawwifi.h>

/*
 * The wireless icon is the only entry point to the wireless UI that a user who
 * does not already know it exists will ever find, so it lives next to the
 * volume icon and behaves like the one in Windows: double-click opens the
 * network chooser, right-click offers the same thing plus Network Connections.
 *
 * Everything here is driven by the shared POLL_TIMER_ID tick in CSysTray, the
 * same way the volume and power icons are updated.  wlansvc is an RPC server
 * that may not be running when we start -- and on a machine with no wireless
 * hardware never will be -- so the client handle is opened lazily and every
 * failure simply leaves the icon hidden rather than being reported.
 */

static HICON g_hIconWireless = NULL;
static HANDLE g_hWlan = NULL;
static int g_nLevel = -1;             /* Level currently displayed, -1 = none */
static BOOL g_bVisible = FALSE;
static CString g_strWirelessTooltip;
static DWORD g_dwClickedAt = 0;       /* When the icon was clicked last */
static BOOL g_bPawWifi = FALSE;       /* The card has a driver of PawOS's own kind, with its own window */

/* Signal quality (0-100) to the number of bars we light up */
#define WIRELESS_LEVEL_HIDDEN       (-1)
#define WIRELESS_LEVEL_DISCONNECTED 0
#define WIRELESS_LEVEL_CABLE        5

static UINT
WirelessIconResource(int nLevel)
{
    switch (nLevel)
    {
        case 1:  return IDI_WIRELESS_1;
        case 2:  return IDI_WIRELESS_2;
        case 3:  return IDI_WIRELESS_3;
        case 4:  return IDI_WIRELESS_4;
        case WIRELESS_LEVEL_CABLE: return IDI_WIRELESS_CABLE;
        default: return IDI_WIRELESS_DISCONNECTED;
    }
}

/*++
* @name OpenWlanHandle
*
* Opens the WLAN client handle, or reports that it is not available yet.
*
* @return TRUE when g_hWlan is usable.
*
*--*/
static BOOL
OpenWlanHandle(VOID)
{
    DWORD dwNegotiatedVersion;
    DWORD dwError;

    if (g_hWlan != NULL)
        return TRUE;

    dwError = WlanOpenHandle(WLAN_API_VERSION_2_0, NULL, &dwNegotiatedVersion, &g_hWlan);
    if (dwError != ERROR_SUCCESS)
    {
        /*
         * wlansvc is demand-started and may lose its RPC binding across a
         * service restart.  Leave the handle NULL and try again on the next
         * poll: there is nothing to report to the user about this.
         */
        g_hWlan = NULL;
        return FALSE;
    }

    return TRUE;
}

static VOID
CloseWlanHandle(VOID)
{
    if (g_hWlan != NULL)
    {
        WlanCloseHandle(g_hWlan, NULL);
        g_hWlan = NULL;
    }
}

/*++
* @name QueryPawWifi
*
* Cards with a driver from Linux don't go through wlansvc yet, see reactos/pawwifi.h
*
* @return TRUE if there is such a card, the parameters are filled in then.
*
*--*/
static BOOL
QueryPawWifi(_Out_ int *pnLevel, _Out_ CString &strTooltip)
{
    PAWWIFI_STATE State;
    DWORD dwGot;
    BOOL bOk;
    HANDLE hCard = CreateFileW(PAWWIFI_DEVICE, GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);

    /* Opened anew each time, so the driver can stop whenever it has to */
    if (hCard == INVALID_HANDLE_VALUE)
        return FALSE;
    bOk = DeviceIoControl(hCard, IOCTL_PAWWIFI_STATE, NULL, 0, &State, sizeof(State), &dwGot, NULL);
    CloseHandle(hCard);
    if (!bOk || dwGot < sizeof(State) || State.Name.Length > sizeof(State.Name.Name))
        return FALSE;

    *pnLevel = WIRELESS_LEVEL_DISCONNECTED;
    strTooltip.LoadStringW(IDS_WIRELESS_NOT_CONNECTED);
    if (State.State == PAWWIFI_ON)
    {
        /* -50 dBm and better is all one can wish for, at -100 there's nothing left */
        int nQuality = State.Signal ? max(1, min(100, 2 * ((int)State.Signal + 100))) : 100;
        WCHAR szName[sizeof(State.Name.Name) + 1];
        int cch = MultiByteToWideChar(CP_UTF8, 0, (LPCSTR)State.Name.Name, State.Name.Length, szName, _countof(szName) - 1);
        CStringW strFormat;

        szName[cch] = UNICODE_NULL;
        *pnLevel = nQuality >= 75 ? 4 : nQuality >= 50 ? 3 : nQuality >= 25 ? 2 : 1;
        strFormat.LoadStringW(IDS_WIRELESS_CONNECTED_TO);
        strTooltip.Format(strFormat, szName, nQuality);
    }
    return TRUE;
}

/*++
* @name QueryWirelessState
*
* Works out what the icon should show: whether there is a wireless adapter at
* all, and if it is associated, the SSID and how strong the signal is.
*
* @param pnLevel
*        Receives WIRELESS_LEVEL_HIDDEN when there is no wireless adapter,
*        WIRELESS_LEVEL_DISCONNECTED when there is one but it is not
*        associated, or 1-4 for the signal strength.
*
* @param strTooltip
*        Receives the tooltip text describing that state.
*
*--*/
static VOID
QueryWirelessState(_Out_ int *pnLevel, _Out_ CString &strTooltip)
{
    PWLAN_INTERFACE_INFO_LIST pIfList = NULL;
    PWLAN_CONNECTION_ATTRIBUTES pConn = NULL;
    DWORD dwSize = 0, dwError, i;
    WLAN_OPCODE_VALUE_TYPE opCode;

    *pnLevel = WIRELESS_LEVEL_HIDDEN;

    g_bPawWifi = QueryPawWifi(pnLevel, strTooltip);
    if (g_bPawWifi)
        return;

    if (!OpenWlanHandle())
        return;

    dwError = WlanEnumInterfaces(g_hWlan, NULL, &pIfList);
    if (dwError != ERROR_SUCCESS || pIfList == NULL)
    {
        /*
         * The handle can go stale when wlansvc restarts, and every later call
         * on it would fail the same way.  Drop it so the next poll reopens.
         */
        CloseWlanHandle();
        return;
    }

    if (pIfList->dwNumberOfItems == 0)
    {
        /* No wireless hardware: the icon has nothing to say, so it stays away */
        WlanFreeMemory(pIfList);
        return;
    }

    /*
     * Only the first adapter is represented.  A second wireless adapter is rare
     * enough that one icon per adapter would cost more tray space than it is
     * worth, and Windows shows one icon here too.
     */
    *pnLevel = WIRELESS_LEVEL_DISCONNECTED;
    strTooltip.LoadStringW(IDS_WIRELESS_NOT_CONNECTED);

    for (i = 0; i < pIfList->dwNumberOfItems; i++)
    {
        if (pIfList->InterfaceInfo[i].isState != wlan_interface_state_connected)
            continue;

        dwError = WlanQueryInterface(g_hWlan,
                                     &pIfList->InterfaceInfo[i].InterfaceGuid,
                                     wlan_intf_opcode_current_connection,
                                     NULL,
                                     &dwSize,
                                     (PVOID *)&pConn,
                                     &opCode);
        if (dwError != ERROR_SUCCESS || pConn == NULL)
            continue;

        if (pConn->isState == wlan_interface_state_connected)
        {
            WLAN_SIGNAL_QUALITY Quality = pConn->wlanAssociationAttributes.wlanSignalQuality;
            PDOT11_SSID pSsid = &pConn->wlanAssociationAttributes.dot11Ssid;
            CStringW strSsid;
            CStringW strFormat;

            /*
             * Signal quality is a percentage; split it into the four bars the
             * icons draw.  Anything above zero lights at least one bar, so a
             * working-but-weak link never looks the same as no link at all.
             */
            if (Quality >= 75)
                *pnLevel = 4;
            else if (Quality >= 50)
                *pnLevel = 3;
            else if (Quality >= 25)
                *pnLevel = 2;
            else
                *pnLevel = 1;

            /*
             * An SSID is a byte string of uSSIDLength bytes and is not NUL
             * terminated.  It is conventionally UTF-8 but nothing enforces
             * that, so convert only the bytes the adapter reported.
             */
            if (pSsid->uSSIDLength > 0 && pSsid->uSSIDLength <= DOT11_SSID_MAX_LENGTH)
            {
                int cch = MultiByteToWideChar(CP_UTF8, 0,
                                              (LPCSTR)pSsid->ucSSID, pSsid->uSSIDLength,
                                              NULL, 0);
                if (cch > 0)
                {
                    LPWSTR pszBuf = strSsid.GetBuffer(cch + 1);
                    MultiByteToWideChar(CP_UTF8, 0,
                                        (LPCSTR)pSsid->ucSSID, pSsid->uSSIDLength,
                                        pszBuf, cch);
                    pszBuf[cch] = UNICODE_NULL;
                    strSsid.ReleaseBuffer();
                }
            }

            if (strSsid.IsEmpty())
                strSsid.LoadStringW(IDS_WIRELESS_HIDDEN_NETWORK);

            strFormat.LoadStringW(IDS_WIRELESS_CONNECTED_TO);
            strTooltip.Format(strFormat, strSsid.GetString(), (int)Quality);
        }

        WlanFreeMemory(pConn);
        pConn = NULL;
        break;
    }

    WlanFreeMemory(pIfList);
}

/*++
* @name CableConnected
*
* Is the PC on a network by something else than the radio? PawOS's own radio
* drivers look like a wired card, so the radio counts as one of the connected
* cards while it is on a network. VPNs have an icon of their own.
*
*--*/
static BOOL
CableConnected(_In_ BOOL bWirelessConnected)
{
    PIP_INTERFACE_INFO pInfo = NULL;
    ULONG cb = 0;
    int nWired = 0, nRadio = 0;

    if (GetInterfaceInfo(NULL, &cb) != ERROR_INSUFFICIENT_BUFFER)
        return FALSE;
    pInfo = (PIP_INTERFACE_INFO)malloc(cb);
    if (pInfo == NULL)
        return FALSE;
    if (GetInterfaceInfo(pInfo, &cb) == NO_ERROR)
    {
        for (LONG i = 0; i < pInfo->NumAdapters; i++)
        {
            MIB_IFROW Row = { 0 };

            Row.dwIndex = pInfo->Adapter[i].Index;
            if (GetIfEntry(&Row) != NO_ERROR ||
                (Row.dwOperStatus != MIB_IF_OPER_STATUS_CONNECTED &&
                 Row.dwOperStatus != MIB_IF_OPER_STATUS_OPERATIONAL))
            {
                continue;
            }
            if (Row.dwType == IF_TYPE_IEEE80211)
            {
                nRadio++;
            }
            else if (Row.dwType == IF_TYPE_ETHERNET_CSMACD)
            {
                CStringW strKey(L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\");
                PCWSTR pszGuid = wcschr(pInfo->Adapter[i].Name, L'{');
                DWORD dwVpn = 0, cbVpn = sizeof(dwVpn);

                if (pszGuid != NULL)
                    SHGetValueW(HKEY_LOCAL_MACHINE, strKey + pszGuid, L"VpnCard", NULL, &dwVpn, &cbVpn);
                if (!dwVpn)
                    nWired++;
            }
        }
    }
    free(pInfo);

    if (bWirelessConnected && nRadio == 0)
        nWired--;
    return nWired > 0;
}

/*++
* @name QueryNetworkState
*
* What the one network icon shows on a PC with a radio: the cable if there is
* one, else the radio. Without a radio the connections' own icon does it.
*
*--*/
static VOID
QueryNetworkState(_Out_ int *pnLevel, _Out_ CString &strTooltip)
{
    static int s_nCable = -1;
    BOOL bCable;

    QueryWirelessState(pnLevel, strTooltip);
    if (*pnLevel == WIRELESS_LEVEL_HIDDEN)
    {
        s_nCable = -1;
        return;
    }

    /* The card and the radio don't change in the same moment: believe a change when it's still there next time */
    bCable = CableConnected(*pnLevel > WIRELESS_LEVEL_DISCONNECTED);
    if (bCable && s_nCable != 0)
    {
        *pnLevel = WIRELESS_LEVEL_CABLE;
        strTooltip.LoadStringW(IDS_WIRELESS_CABLE);
    }
    s_nCable = bCable;
}

static VOID
TellConnectionIcons(VOID)
{
    HWND hwndTaskbar = FindWindowW(L"Shell_TrayWnd", NULL);

    if (g_bVisible)
        SetPropW(hwndTaskbar, PAWWIFI_SIGN_THERE, ULongToHandle(1));
    else
        RemovePropW(hwndTaskbar, PAWWIFI_SIGN_THERE);
}

/*++
* @name _RunWirelessUI
*
* Opens the wireless network chooser.
*
*--*/
static VOID
_RunWirelessUI(_In_ CSysTray * pSysTray)
{
    ShellExecuteW(pSysTray->GetHWnd(), L"open", g_bPawWifi ? L"pawwifi.exe" : L"wlanui.exe", PAWWIFI_BY_SIGN, NULL, SW_SHOWNORMAL);
}

/*++
* @name _ClickClosedUI
*
* Any click outside closes the chooser, one on the icon as well. That one was
* meant to close it, so it must not open it again.
*
*--*/
static BOOL
_ClickClosedUI(VOID)
{
    DWORD dwClosed = HandleToULong(GetPropW(FindWindowW(L"Shell_TrayWnd", NULL), PAWWIFI_CLOSED_AT));
    LONG lApart = (LONG)(dwClosed - g_dwClickedAt);

    return dwClosed != 0 && lApart > -400 && lApart < 400;
}

static VOID
_RunNetworkConnections(_In_ CSysTray * pSysTray)
{
    ShellExecuteW(pSysTray->GetHWnd(), L"open", L"rundll32.exe",
                  L"shell32.dll,Control_RunDLL ncpa.cpl", NULL, SW_SHOWNORMAL);
}

static VOID
_ShowContextMenu(_In_ CSysTray * pSysTray)
{
    WCHAR strView[128];
    WCHAR strOpen[128];
    HMENU hPopup;
    POINT pt;
    DWORD id;

    LoadStringW(g_hInstance, IDS_WIRELESS_VIEW_NETWORKS, strView, _countof(strView));
    LoadStringW(g_hInstance, IDS_WIRELESS_OPEN_CONNECTIONS, strOpen, _countof(strOpen));

    hPopup = CreatePopupMenu();
    if (hPopup == NULL)
        return;

    AppendMenuW(hPopup, MF_STRING, IDS_WIRELESS_VIEW_NETWORKS, strView);
    AppendMenuW(hPopup, MF_STRING, IDS_WIRELESS_OPEN_CONNECTIONS, strOpen);
    SetMenuDefaultItem(hPopup, IDS_WIRELESS_VIEW_NETWORKS, FALSE);

    /*
     * Right/bottom aligned and owned by the systray window, exactly as the
     * volume and hotplug menus are: the cursor sits a few pixels from the
     * bottom-right corner when the icon is clicked, so a menu laid out down
     * and to the right of it would be placed off-screen.
     */
    SetForegroundWindow(pSysTray->GetHWnd());
    GetCursorPos(&pt);

    id = TrackPopupMenuEx(hPopup,
                          TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTALIGN | TPM_BOTTOMALIGN,
                          pt.x, pt.y, pSysTray->GetHWnd(), NULL);

    DestroyMenu(hPopup);

    switch (id)
    {
        case IDS_WIRELESS_VIEW_NETWORKS:
            _RunWirelessUI(pSysTray);
            break;
        case IDS_WIRELESS_OPEN_CONNECTIONS:
            _RunNetworkConnections(pSysTray);
            break;
    }
}

/*++
* @name Wireless_UpdateIcon
*
* Brings the tray icon in line with nLevel, adding, hiding or reloading it only
* when something actually changed.
*
*--*/
static HRESULT
Wireless_UpdateIcon(_In_ CSysTray * pSysTray, int nLevel, CString &strTooltip)
{
    BOOL bVisible = (nLevel != WIRELESS_LEVEL_HIDDEN);
    BOOL bWasVisible = g_bVisible;
    HRESULT hr;

    if (nLevel == g_nLevel && bVisible == g_bVisible)
    {
        /*
         * The tooltip carries the signal percentage, which changes constantly
         * on an idle link.  Refresh the text without reloading the icon.
         */
        if (bVisible && strTooltip != g_strWirelessTooltip)
        {
            g_strWirelessTooltip = strTooltip;
            return pSysTray->NotifyIcon(NIM_MODIFY, ID_ICON_WIRELESS,
                                        g_hIconWireless, g_strWirelessTooltip);
        }
        return S_OK;
    }

    if (bVisible && nLevel != g_nLevel)
    {
        HICON hNew = (HICON)LoadImageW(g_hInstance,
                                       MAKEINTRESOURCEW(WirelessIconResource(nLevel)),
                                       IMAGE_ICON,
                                       GetSystemMetrics(SM_CXSMICON),
                                       GetSystemMetrics(SM_CYSMICON),
                                       0);
        if (hNew != NULL)
        {
            if (g_hIconWireless != NULL)
                DestroyIcon(g_hIconWireless);
            g_hIconWireless = hNew;
        }
    }

    g_nLevel = nLevel;
    g_bVisible = bVisible;
    g_strWirelessTooltip = strTooltip;
    TellConnectionIcons();

    if (!bVisible)
    {
        hr = bWasVisible
            ? pSysTray->NotifyIcon(NIM_DELETE, ID_ICON_WIRELESS,
                                   g_hIconWireless, g_strWirelessTooltip)
            : S_OK;
        if (g_hIconWireless != NULL)
        {
            DestroyIcon(g_hIconWireless);
            g_hIconWireless = NULL;
        }
        return hr;
    }

    return pSysTray->NotifyIcon(bWasVisible ? NIM_MODIFY : NIM_ADD,
                                ID_ICON_WIRELESS,
                                g_hIconWireless, g_strWirelessTooltip);
}

/* HANDLER ENTRY POINTS ******************************************************/

HRESULT STDMETHODCALLTYPE Wireless_Init(_In_ CSysTray * pSysTray)
{
    int nLevel;
    CString strTooltip;

    TRACE("Wireless_Init\n");

    QueryNetworkState(&nLevel, strTooltip);

    if (strTooltip.IsEmpty())
        strTooltip.LoadStringW(IDS_WIRELESS_NOT_CONNECTED);

    g_nLevel = nLevel;
    g_bVisible = (nLevel != WIRELESS_LEVEL_HIDDEN);
    g_strWirelessTooltip = strTooltip;
    TellConnectionIcons();

    if (!g_bVisible)
        return S_OK;

    g_hIconWireless = (HICON)LoadImageW(g_hInstance,
                                        MAKEINTRESOURCEW(WirelessIconResource(nLevel)),
                                        IMAGE_ICON,
                                        GetSystemMetrics(SM_CXSMICON),
                                        GetSystemMetrics(SM_CYSMICON),
                                        0);

    return pSysTray->NotifyIcon(NIM_ADD, ID_ICON_WIRELESS,
                                g_hIconWireless, g_strWirelessTooltip);
}

HRESULT STDMETHODCALLTYPE Wireless_Update(_In_ CSysTray * pSysTray)
{
    int nLevel;
    CString strTooltip;

    QueryNetworkState(&nLevel, strTooltip);

    if (strTooltip.IsEmpty())
        strTooltip.LoadStringW(IDS_WIRELESS_NOT_CONNECTED);

    return Wireless_UpdateIcon(pSysTray, nLevel, strTooltip);
}

HRESULT STDMETHODCALLTYPE Wireless_Shutdown(_In_ CSysTray * pSysTray)
{
    TRACE("Wireless_Shutdown\n");

    CloseWlanHandle();

    if (g_hIconWireless != NULL)
    {
        DestroyIcon(g_hIconWireless);
        g_hIconWireless = NULL;
    }

    g_nLevel = WIRELESS_LEVEL_HIDDEN;
    g_bVisible = FALSE;
    TellConnectionIcons();

    return pSysTray->NotifyIcon(NIM_DELETE, ID_ICON_WIRELESS, NULL, NULL);
}

HRESULT STDMETHODCALLTYPE Wireless_Message(_In_ CSysTray * pSysTray, UINT uMsg, WPARAM wParam, LPARAM lParam, LRESULT &lResult)
{
    TRACE("Wireless_Message uMsg=%d, wParam=%x, lParam=%x\n", uMsg, wParam, lParam);

    switch (uMsg)
    {
        case WM_USER + 220:
            if (wParam == WIRELESS_SERVICE_FLAG)
            {
                if (lParam)
                {
                    pSysTray->EnableService(WIRELESS_SERVICE_FLAG, TRUE);
                    return Wireless_Init(pSysTray);
                }
                else
                {
                    pSysTray->EnableService(WIRELESS_SERVICE_FLAG, FALSE);
                    return Wireless_Shutdown(pSysTray);
                }
            }
            return S_FALSE;

        case WM_USER + 221:
            if (wParam == WIRELESS_SERVICE_FLAG)
            {
                lResult = (LRESULT)pSysTray->IsServiceEnabled(WIRELESS_SERVICE_FLAG);
                return S_OK;
            }
            return S_FALSE;

        case WM_TIMER:
            if (wParam == WIRELESS_TIMER_ID)
            {
                /*
                 * A single click that was not followed by a second one inside
                 * the double-click time: the chooser is what a single click is
                 * for, matching the volume icon's single-click slider.
                 */
                KillTimer(pSysTray->GetHWnd(), WIRELESS_TIMER_ID);
                if (!_ClickClosedUI())
                    _RunWirelessUI(pSysTray);
            }
            break;

        case ID_ICON_WIRELESS:
            switch (lParam)
            {
                case WM_LBUTTONDOWN:
                    g_dwClickedAt = GetTickCount();
                    SetTimer(pSysTray->GetHWnd(), WIRELESS_TIMER_ID, GetDoubleClickTime(), NULL);
                    break;

                case WM_LBUTTONDBLCLK:
                    KillTimer(pSysTray->GetHWnd(), WIRELESS_TIMER_ID);
                    if (!_ClickClosedUI())
                        _RunWirelessUI(pSysTray);
                    break;

                case WM_RBUTTONUP:
                    _ShowContextMenu(pSysTray);
                    break;

                default:
                    break;
            }
            return S_OK;

        default:
            return S_FALSE;
    }

    return S_FALSE;
}

/* EOF */
