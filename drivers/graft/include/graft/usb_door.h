/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     What a grafted USB driver has to bring if programs open its gadgets (-DGRAFT_USB_DOOR).
 *              NT side only. usb/usb_glue.c calls these; lxuvc/camera_nt.c is the example.
 */

#pragma once

/* One per gadget, before anything else */
NTSTATUS UsbDoorCreate(PDEVICE_OBJECT Bus, PVOID *Door);
/* Linux's driver has the gadget. Dev: for the kpi_ functions. An error: no use for this gadget */
NTSTATUS UsbDoorOpen(PVOID Door, void *Dev);
/* Before Linux's driver lets go. May come more than once, and without UsbDoorOpen */
void     UsbDoorShut(PVOID Door);
/* Nobody is inside any more */
void     UsbDoorFree(PVOID Door);
/* IRP_MJ_CREATE, _CLEANUP, _CLOSE, _DEVICE_CONTROL. Completes them */
NTSTATUS UsbDoorDispatch(PVOID Door, PIRP Irp);
