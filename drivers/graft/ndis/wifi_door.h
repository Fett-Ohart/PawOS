/* wifi_door.c: how programs reach the Wi-Fi card. Called by ndis_glue.c, at PASSIVE_LEVEL. */
#pragma once
#include <graft/host_wifi.h>

void WifiDoorStart(void *Host, void *Kpi);  /* the card runs. Host is what host_wifi_event() gets */
void WifiDoorStop(void *Host);              /* the card goes: no kpi_wifi_ call may be running or start after this returns */
