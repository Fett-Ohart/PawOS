/*
 * PROJECT:     PawOS iphlpapi
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Telling programs when addresses, routes or network cards change
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Programs built on GLib or Qt don't start without these calls. The caller is
 * signed up, and gets the first call when it asks for one. PawOS's network
 * driver doesn't report changes yet, so no further call comes.
 */

#include "iphlpapi_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(iphlpapi);

#define NOTIFY_MAGIC 0x5057434e

typedef struct _NOTIFY_REQUEST
{
    DWORD Magic;
} NOTIFY_REQUEST, *PNOTIFY_REQUEST;

static DWORD
SignUp(ADDRESS_FAMILY Family, PVOID Callback, HANDLE *Handle)
{
    PNOTIFY_REQUEST Request;

    if (!Callback || !Handle ||
        (Family != AF_UNSPEC && Family != AF_INET && Family != AF_INET6))
    {
        return ERROR_INVALID_PARAMETER;
    }

    Request = HeapAlloc(GetProcessHeap(), 0, sizeof(*Request));
    if (!Request)
        return ERROR_NOT_ENOUGH_MEMORY;

    FIXME("later changes are not reported yet\n");
    Request->Magic = NOTIFY_MAGIC;
    *Handle = Request;
    return NO_ERROR;
}

DWORD WINAPI
NotifyIpInterfaceChange(ADDRESS_FAMILY Family, PIPINTERFACE_CHANGE_CALLBACK Callback,
                        PVOID CallerContext, BOOLEAN InitialNotification, HANDLE *NotificationHandle)
{
    DWORD Error = SignUp(Family, Callback, NotificationHandle);

    if (!Error && InitialNotification)
        Callback(CallerContext, NULL, MibInitialNotification);
    return Error;
}

DWORD WINAPI
NotifyUnicastIpAddressChange(ADDRESS_FAMILY Family, PUNICAST_IPADDRESS_CHANGE_CALLBACK Callback,
                             PVOID CallerContext, BOOLEAN InitialNotification, HANDLE *NotificationHandle)
{
    DWORD Error = SignUp(Family, Callback, NotificationHandle);

    if (!Error && InitialNotification)
        Callback(CallerContext, NULL, MibInitialNotification);
    return Error;
}

DWORD WINAPI
NotifyRouteChange2(ADDRESS_FAMILY Family, PIPFORWARD_CHANGE_CALLBACK Callback,
                   PVOID CallerContext, BOOLEAN InitialNotification, HANDLE *NotificationHandle)
{
    DWORD Error = SignUp(Family, Callback, NotificationHandle);

    if (!Error && InitialNotification)
        Callback(CallerContext, NULL, MibInitialNotification);
    return Error;
}

DWORD WINAPI
CancelMibChangeNotify2(HANDLE NotificationHandle)
{
    PNOTIFY_REQUEST Request = NotificationHandle;

    if (!Request || Request == INVALID_HANDLE_VALUE || Request->Magic != NOTIFY_MAGIC)
        return ERROR_INVALID_PARAMETER;

    Request->Magic = 0;
    HeapFree(GetProcessHeap(), 0, Request);
    return NO_ERROR;
}
