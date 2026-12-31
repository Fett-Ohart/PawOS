/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     Bluetooth's part of the border between the Linux side and the NT side. See host.h for the rules
 */
#pragma once
#include <graft/host.h>

/* Linux side (kernel/families/bt/btdoor.c), for programs. PASSIVE_LEVEL */
struct pawbt_call;
BORDER int  kpi_bt_open(void **door);
BORDER void kpi_bt_ask(void *door, struct pawbt_call *call, void *data, void *listener, h_u32 pid, const char *name);
BORDER void kpi_bt_wake(void *door);    /* the last handle is gone: whoever still waits has to come back */
BORDER void kpi_bt_close(void *door);

/* An adapter that lives on the other end of a wire (pretend.c): bytes as H4, one byte of kind in front of each packet */
BORDER int  kpi_bt_wire_add(void *host, void **adapter);
BORDER void kpi_bt_wire_received(void *adapter, const void *bytes, h_u32 count); /* PASSIVE_LEVEL */
BORDER void kpi_bt_wire_remove(void *adapter);
BORDER void host_bt_wire_send(void *host, const void *packet, h_u32 count);      /* up to DISPATCH_LEVEL, copies */

/* NT side (bt/btdoor_nt.c) */
#ifndef __KERNEL__
int  bt_door_start(void *driver_object);                     /* adds \\\\.\\PawBluetooth. Returns 0 when it's there. The driver has to pass on create, cleanup, close, device control and internal device control */
int  bt_door_irp(void *device, void *irp, int *status);      /* 1: it was for that device, and is done */
void bt_door_end(void);
/* bt/rfcomm_nt.c, \\Device\\RfComm for Winsock. btdoor_nt.c calls these */
int  rfcomm_start(void *driver_object);
int  rfcomm_irp(void *device, void *irp, int *status);
void rfcomm_end(void);
#endif
