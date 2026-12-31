/*
 * PROJECT:     PawOS network files driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Inside the driver
 */
#pragma once

#include <ntifs.h>
#include <pseh/pseh2.h>
#include "smb2rdr.h"

#define TAG_RDR 'rdRP'
#define SWEEP_SECONDS 5

/* One request on its way to the service and back */
typedef struct _RDR_ITEM {
    LIST_ENTRY Link;
    LONG Refs;
    enum { ItemQueued, ItemTaking, ItemWaiting, ItemFilling, ItemDone } State;
    BOOLEAN Linked;
    BOOLEAN Abandoned;
    KEVENT Done;
    RDR_REQUEST Request;
    PVOID Name;                 /* pool, freed with the item */
    PVOID Data;                 /* the caller's, resident, not freed */
    RDR_REPLY Reply;
} RDR_ITEM, *PRDR_ITEM;

typedef struct _RDR_FCB {
    FSRTL_COMMON_FCB_HEADER Header;     /* first */
    SECTION_OBJECT_POINTERS Sections;
    ERESOURCE MainResource;
    ERESOURCE PagingIoResource;
    LIST_ENTRY Link;                    /* RdrFcbList */
    LIST_ENTRY Ccbs;
    LONG Refs;                          /* file objects, and the sweeper */
    LONG Handles;                       /* file objects still in use */
    ULONG64 Owner;
    ULONG64 Written;                    /* the server's time */
    ULONG64 WriteHandle;                /* kept for what is still mapped */
    BOOLEAN IsDirectory;
    UNICODE_STRING Name;                /* \server\share\path */
    ULONG ShareLength;                  /* bytes of \server\share in it */
} RDR_FCB, *PRDR_FCB;

typedef struct _RDR_CCB {
    LIST_ENTRY Link;
    PRDR_FCB Fcb;
    ULONG64 Handle;                     /* 0: closed on the server */
    ACCESS_MASK Access;
    BOOLEAN TargetOnly;                 /* only names the target of a rename */
    BOOLEAN DeleteOnClose;
    BOOLEAN Listed;                     /* gave out a list already */
    BOOLEAN CleanedUp;
    UNICODE_STRING Pattern;
    UNICODE_STRING NotifyName;          /* upper case, for FsRtlNotify */
} RDR_CCB, *PRDR_CCB;

/* The device object itself was opened, by the service for one */
typedef struct _RDR_DEVICE_CCB {
    BOOLEAN IsService;
} RDR_DEVICE_CCB, *PRDR_DEVICE_CCB;

extern PDEVICE_OBJECT RdrDevice;

/* queue.c */
VOID RdrInitQueue(VOID);
VOID RdrServiceUp(VOID);
VOID RdrServiceDown(VOID);
/* Name is copied. Data has to be resident until this returns. */
NTSTATUS RdrCall(_In_ PRDR_REQUEST Request, _In_opt_ PCUNICODE_STRING Name,
                 _Inout_opt_ PVOID Data, _Out_ PRDR_REPLY Reply);
VOID RdrCloseHandle(_In_ ULONG64 Handle);
NTSTATUS RdrGetRequest(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS RdrPutReply(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);

/* create.c */
NTSTATUS RdrCreate(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS RdrCleanup(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS RdrClosed(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS RdrQueryPath(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS RdrInitFcbs(VOID);
VOID RdrExitFcbs(VOID);
NTSTATUS RdrSetFcbName(_In_ PRDR_FCB Fcb, _In_ PCUNICODE_STRING Name);
VOID RdrNotify(_In_ PCUNICODE_STRING Name, _In_ ULONG Filter,
               _In_ ULONG Action);
extern PNOTIFY_SYNC RdrNotifySync;
extern LIST_ENTRY RdrNotifyList;

/* file.c */
NTSTATUS RdrRead2(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS RdrWrite2(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS RdrFlushBuffers(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS RdrLockControl(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);

/* info.c */
NTSTATUS RdrQueryInfo(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS RdrSetInfo(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS RdrQueryVolume(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS RdrQuerySecurity(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS RdrSetSecurity(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS RdrDirectory(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack);
NTSTATUS RdrQueryServer(_In_ PRDR_CCB Ccb, _In_ ULONG Type, _In_ ULONG Class,
                        _In_ ULONG Extra, _Out_ PVOID Buffer,
                        _In_ ULONG Length, _Out_ PULONG Done);
