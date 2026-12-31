/*
 * PROJECT:     PawOS shell
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The text box for network addresses ("msctls_netaddress")
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * It is an edit control that can tell whether there is a proper address in it. Programs made with MFC register it when
 * they start, whether they use it or not.
 */

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <ip2string.h>

#define WC_NETADDRESSW          L"msctls_netaddress"
#define NCM_GETADDRESS          (WM_USER + 1)
#define NCM_SETALLOWTYPE        (WM_USER + 2)
#define NCM_GETALLOWTYPE        (WM_USER + 3)
#define NCM_DISPLAYERRORTIP     (WM_USER + 4)

#define NET_STRING_IPV4_ADDRESS             0x00000001
#define NET_STRING_IPV4_SERVICE             0x00000002
#define NET_STRING_IPV4_NETWORK             0x00000004
#define NET_STRING_IPV6_ADDRESS             0x00000008
#define NET_STRING_IPV6_ADDRESS_NO_SCOPE    0x00000010
#define NET_STRING_IPV6_SERVICE             0x00000020
#define NET_STRING_IPV6_SERVICE_NO_SCOPE    0x00000040
#define NET_STRING_IPV6_NETWORK             0x00000080
#define NET_STRING_NAMED_ADDRESS            0x00000100
#define NET_STRING_NAMED_SERVICE            0x00000200

typedef enum _NET_ADDRESS_FORMAT
{
    NET_ADDRESS_FORMAT_UNSPECIFIED,
    NET_ADDRESS_DNS_NAME,
    NET_ADDRESS_IPV4,
    NET_ADDRESS_IPV6
} NET_ADDRESS_FORMAT;

typedef struct _NET_ADDRESS_INFO
{
    NET_ADDRESS_FORMAT Format;
    union
    {
        struct
        {
            WCHAR Address[256];
            WCHAR Port[6];
        } NamedAddress;
        SOCKADDR_IN Ipv4Address;
        SOCKADDR_IN6 Ipv6Address;
    } u;
} NET_ADDRESS_INFO;

typedef struct _NC_ADDRESS
{
    NET_ADDRESS_INFO *pAddrInfo;
    USHORT PortNumber;
    BYTE PrefixLength;
} NC_ADDRESS;

static WNDPROC pfnEdit;
static int cbEdit;

/** Cuts "/24" or ":80" off the end. The number is 0 if there is none, FALSE if it isn't a proper one. */
static BOOL
CutNumber(PWSTR pwsz, WCHAR ch, ULONG ulMax, PULONG pulNumber)
{
    PWSTR p = wcsrchr(pwsz, ch), pwszEnd;

    *pulNumber = 0;
    if (!p)
        return TRUE;
    if (p[1] < L'0' || p[1] > L'9')
        return FALSE;
    *pulNumber = wcstoul(p + 1, &pwszEnd, 10);
    if (*pwszEnd || *pulNumber > ulMax)
        return FALSE;
    *p = 0;
    return TRUE;
}

static BOOL
IsName(PCWSTR pwsz)
{
    PCWSTR p;

    if (!*pwsz || *pwsz == L'.' || *pwsz == L'-' || wcslen(pwsz) > 255)
        return FALSE;
    for (p = pwsz; *p; p++)
    {
        if (*p < 0x80 && !iswalnum(*p) && !wcschr(L"-._", *p))
            return FALSE;
    }
    return TRUE;
}

static BOOL
ParseAddress(PCWSTR pwszText, ULONG ulTypes, NC_ADDRESS *pAddress)
{
    IN_ADDR Address4;
    IN6_ADDR Address6;
    NET_ADDRESS_INFO *pInfo = pAddress->pAddrInfo;
    PCWSTR pwszEnd;
    ULONG ulNumber, ulScope;
    USHORT usPort;
    WCHAR wsz[300];

    if (wcslen(pwszText) >= ARRAYSIZE(wsz))
        return FALSE;

    if (ulTypes & (NET_STRING_IPV4_ADDRESS | NET_STRING_IPV4_SERVICE | NET_STRING_IPV4_NETWORK))
    {
        wcscpy(wsz, pwszText);
        ulNumber = 32;
        if (RtlIpv4StringToAddressExW(wsz, TRUE, &Address4, &usPort) == 0 &&
            (ulTypes & (usPort ? NET_STRING_IPV4_SERVICE : NET_STRING_IPV4_ADDRESS)))
            goto Four;
        usPort = 0;
        if ((ulTypes & NET_STRING_IPV4_NETWORK) && wcschr(wsz, L'/') && CutNumber(wsz, L'/', 32, &ulNumber) &&
            RtlIpv4StringToAddressW(wsz, TRUE, &pwszEnd, &Address4) == 0 && !*pwszEnd)
            goto Four;
    }
    if (ulTypes & (NET_STRING_IPV6_ADDRESS | NET_STRING_IPV6_ADDRESS_NO_SCOPE | NET_STRING_IPV6_SERVICE |
                   NET_STRING_IPV6_SERVICE_NO_SCOPE | NET_STRING_IPV6_NETWORK))
    {
        wcscpy(wsz, pwszText);
        ulNumber = 128;
        if (RtlIpv6StringToAddressExW(wsz, &Address6, &ulScope, &usPort) == 0 &&
            (ulTypes & (usPort ? NET_STRING_IPV6_SERVICE | (ulScope ? 0 : NET_STRING_IPV6_SERVICE_NO_SCOPE) :
                                 NET_STRING_IPV6_ADDRESS | (ulScope ? 0 : NET_STRING_IPV6_ADDRESS_NO_SCOPE))))
            goto Six;
        ulScope = usPort = 0;
        if ((ulTypes & NET_STRING_IPV6_NETWORK) && wcschr(wsz, L'/') && CutNumber(wsz, L'/', 128, &ulNumber) &&
            RtlIpv6StringToAddressW(wsz, &pwszEnd, &Address6) == 0 && !*pwszEnd)
            goto Six;
    }
    if (ulTypes & (NET_STRING_NAMED_ADDRESS | NET_STRING_NAMED_SERVICE))
    {
        wcscpy(wsz, pwszText);
        if (CutNumber(wsz, L':', 65535, &ulNumber) && IsName(wsz) &&
            (ulTypes & (ulNumber ? NET_STRING_NAMED_SERVICE : NET_STRING_NAMED_ADDRESS)))
        {
            pInfo->Format = NET_ADDRESS_DNS_NAME;
            wcscpy(pInfo->u.NamedAddress.Address, wsz);
            pInfo->u.NamedAddress.Port[0] = 0;
            if (ulNumber)
                wsprintfW(pInfo->u.NamedAddress.Port, L"%lu", ulNumber);
            pAddress->PortNumber = (USHORT)ulNumber;
            pAddress->PrefixLength = 0;
            return TRUE;
        }
    }
    return FALSE;

Four:
    ZeroMemory(&pInfo->u.Ipv4Address, sizeof(pInfo->u.Ipv4Address));
    pInfo->Format = NET_ADDRESS_IPV4;
    pInfo->u.Ipv4Address.sin_family = AF_INET;
    pInfo->u.Ipv4Address.sin_port = usPort;
    pInfo->u.Ipv4Address.sin_addr = Address4;
    goto Done;

Six:
    ZeroMemory(&pInfo->u.Ipv6Address, sizeof(pInfo->u.Ipv6Address));
    pInfo->Format = NET_ADDRESS_IPV6;
    pInfo->u.Ipv6Address.sin6_family = AF_INET6;
    pInfo->u.Ipv6Address.sin6_port = usPort;
    pInfo->u.Ipv6Address.sin6_addr = Address6;
    pInfo->u.Ipv6Address.sin6_scope_id = ulScope;

Done:
    /* The one in the address is in the order of the network, this one isn't */
    pAddress->PortNumber = (USHORT)((usPort << 8) | (usPort >> 8));
    pAddress->PrefixLength = (BYTE)ulNumber;
    return TRUE;
}

static LRESULT CALLBACK
NetAddressProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    WCHAR wszText[300];

    switch (uMsg)
    {
        case NCM_GETADDRESS:
            if (!lParam || !((NC_ADDRESS*)lParam)->pAddrInfo)
                return E_INVALIDARG;
            if (!GetWindowTextLengthW(hWnd))
                return S_FALSE;
            GetWindowTextW(hWnd, wszText, ARRAYSIZE(wszText));
            return ParseAddress(wszText, GetWindowLongW(hWnd, cbEdit), (NC_ADDRESS*)lParam) ? S_OK : E_INVALIDARG;

        case NCM_SETALLOWTYPE:
            SetWindowLongW(hWnd, cbEdit, (LONG)wParam);
            return S_OK;

        case NCM_GETALLOWTYPE:
            return GetWindowLongW(hWnd, cbEdit);

        case NCM_DISPLAYERRORTIP:
            /* The program asked for it because the address is wrong */
            SetFocus(hWnd);
            SendMessageW(hWnd, EM_SETSEL, 0, -1);
            MessageBeep(MB_ICONWARNING);
            return S_OK;
    }
    return CallWindowProcW(pfnEdit, hWnd, uMsg, wParam, lParam);
}

/***********************************************************************
 * InitNetworkAddressControl [SHELL32.@]
 */
BOOL WINAPI
InitNetworkAddressControl(VOID)
{
    WNDCLASSEXW Class;

    Class.cbSize = sizeof(Class);
    if (!GetClassInfoExW(NULL, L"Edit", &Class))
        return FALSE;
    pfnEdit = Class.lpfnWndProc;
    cbEdit = Class.cbWndExtra;
    Class.lpfnWndProc = NetAddressProc;
    Class.cbWndExtra += sizeof(LONG);
    Class.lpszClassName = WC_NETADDRESSW;
    Class.hInstance = GetModuleHandleW(L"shell32.dll");
    Class.style |= CS_GLOBALCLASS;
    return RegisterClassExW(&Class) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}
