/*
 * PROJECT:     PawOS pretend CD drives
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the two halves of pawdisc.sys share
 */

#pragma once

#include <ntifs.h>
#include <ntddk.h>
#include <ntdddisk.h>
#include <ntddscsi.h>
#include <ntddcdrm.h>
#include <scsi.h>
#include <ntstrsafe.h>
#include <pseh/pseh2.h>
#include <sptilib.h>
#include <drivers/pawdisc.h>

#define TAG 'csDP'
#define SECTOR 2048
#define MAX_TRANSFER 0x10000
#define MAX_PAGES (MAX_TRANSFER / PAGE_SIZE + 1)

/* A disc image in a drive of its own */
typedef struct _DISC
{
    LIST_ENTRY Entry;           /* in Discs, until its device object is deleted */
    LONG References;            /* the device object, the worker, and whoever looks at it */
    ULONG Slot;                 /* never twice at the same time: it names the device */
    ULONG Flags;                /* PAWDISC_... */
    BOOLEAN Gone;               /* ejected. Under Lock and ListLock */
    BOOLEAN Told;               /* PnP knows the device object. ListLock */
    BOOLEAN Claimed;            /* by cdrom.sys */
    BOOLEAN Locked;             /* a program wants the disc to stay in */
    PDEVICE_OBJECT Pdo;
    PFILE_OBJECT Owner;         /* goes away with this handle. NULL: stays */
    HANDLE File;                /* ours, a kernel handle */
    PFILE_OBJECT FileObject;
    ULONGLONG Size;
    ULONG Sectors;
    KSPIN_LOCK Lock;
    LIST_ENTRY Waiting;         /* SRBs for the worker */
    KSEMAPHORE Wake;
    WCHAR Path[PAWDISC_MAX_PATH];
} DISC;

/* scsi.c: carries out one command. Called by the worker at PASSIVE_LEVEL.
   Sets *Eject when the disc is to come out. */
void RunSrb(DISC *d, PSCSI_REQUEST_BLOCK Srb, PUCHAR Data, BOOLEAN *Eject);
void FillInquiry(PINQUIRYDATA i);
