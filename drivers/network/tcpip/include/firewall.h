/*
 * PROJECT:     PawOS firewall
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The firewall's hooks in the TCP/IP driver
 */

#pragma once

/* A program that opened an address, as the firewall sees it */
typedef struct _FW_PROGRAM {
    LONG RefCount;
    BOOLEAN Quiet;      /* part of the system: stay silent, never ask */
    USHORT Length;      /* of Path and Key, in bytes, without the final zero */
    PWCHAR Path;        /* NT path as the user will see it */
    WCHAR Key[1];       /* the same in capitals, for comparing; Path follows */
} FW_PROGRAM, *PFW_PROGRAM;

NTSTATUS FwStartup(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath);
VOID FwShutdown(VOID);

/* TRUE if the datagram may go to the protocol handler. IRQL <= DISPATCH_LEVEL */
BOOLEAN FwCheckIncoming(PIP_INTERFACE Interface, PIP_PACKET IPPacket);

/* Takes note of a datagram we send, so that its answer is let in */
VOID FwNoteOutgoing(PIP_INTERFACE Interface, PIP_PACKET IPPacket);

/* Closes the doors for the home network that were opened for this address */
VOID FwAddressGone(PIP_INTERFACE Interface);

/* The program behind the current process, NULL if it has none. PASSIVE_LEVEL */
PFW_PROGRAM FwGetCurrentProgram(VOID);
VOID FwReleaseProgram(PFW_PROGRAM Program);

/* Requests from firewall.cpl. TRUE if the request was for the firewall */
BOOLEAN FwDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp, PNTSTATUS Status);

/* EOF */
