/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     How programs reach the Wi-Fi card. So far it only leaves a trace in the log.
 */
#include <ndis.h>
#include "wifi_door.h"

void WifiDoorStart(void *Host, void *Kpi)
{
    UNREFERENCED_PARAMETER(Host);
    UNREFERENCED_PARAMETER(Kpi);
}

void WifiDoorStop(void *Host)
{
    UNREFERENCED_PARAMETER(Host);
}

BORDER void host_wifi_event(void *host, const struct host_wifi_event *e)
{
    static const char *const Names[] = { "?", "scanned", "connected", "refused", "left", "bad MIC", "radio" };
    UNREFERENCED_PARAMETER(host);
    DbgPrint("graft: Wi-Fi: %s, status %d, %u MHz\n", Names[e->kind < RTL_NUMBER_OF(Names) ? e->kind : 0], e->status, e->mhz);
}
