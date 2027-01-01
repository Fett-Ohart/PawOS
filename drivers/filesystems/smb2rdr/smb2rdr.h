/*
 * PROJECT:     PawOS network files driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the driver and its service (smb2d) say to each other
 *
 * The driver knows Windows' side of a file, the service knows the network.
 * Several threads of the service ask for work, do it and hand in the result.
 */
#ifndef _SMB2RDR_H_
#define _SMB2RDR_H_

#define SMB2RDR_DEVICE_NAME         L"\\Device\\smb2rdr"
#define SMB2RDR_LINK_NAME           L"\\??\\smb2rdr"
#define SMB2RDR_USER_DEVICE_NAME    L"\\\\.\\smb2rdr"
#define SMB2RDR_PROVIDER_NAME       L"Microsoft Windows Network"

#define SMB2RDR_CTL(code, method) \
    CTL_CODE(FILE_DEVICE_NETWORK_REDIRECTOR, 0x800 | (code), method, \
             FILE_ANY_ACCESS)

/* Waits for work. Output: RDR_REQUEST, name, data. */
#define IOCTL_SMB2RDR_GET    SMB2RDR_CTL(0, METHOD_OUT_DIRECT)
/* Hands in a result. Input: RDR_REPLY. "Output" buffer: the data to read from.
 * Fails with STATUS_CANCELLED if nobody waits for it any more. */
#define IOCTL_SMB2RDR_REPLY  SMB2RDR_CTL(1, METHOD_IN_DIRECT)
/* Wakes all waiting threads, from now on GET fails */
#define IOCTL_SMB2RDR_STOP   SMB2RDR_CTL(2, METHOD_BUFFERED)

#define RDR_MAX_DATA    (256 * 1024)    /* in one request */
#define RDR_MAX_NAME    0xFFFE          /* bytes */
#define RDR_BUFFER_SIZE (sizeof(RDR_REQUEST) + 0x10000 + RDR_MAX_DATA)

typedef enum _RDR_OP {
    RdrCheck = 1,       /* name: server\share */
    RdrOpen,            /* name: server\share\path; Arg: access, attributes,
                         * sharing, disposition, options */
    RdrClose,
    RdrRead,
    RdrWrite,
    RdrFlush,
    RdrList,            /* Arg: class, flags; name: pattern */
    RdrQuery,           /* Arg: type, class, extra */
    RdrSet,             /* Arg: type, class, extra */
    RdrRename,          /* Arg: replace; name: the path below the share */
    RdrLock             /* Arg: flags, length low, length high */
} RDR_OP;

typedef struct _RDR_REQUEST {
    ULONG64 Id;
    ULONG64 Owner;      /* the logon session it is for */
    ULONG64 Handle;
    ULONG64 Offset;
    ULONG Op;
    ULONG Length;       /* bytes wanted, or bytes of data that follow */
    ULONG Arg[6];
    ULONG NameLength;   /* bytes, right behind this */
    ULONG DataOffset;   /* from the start of this */
} RDR_REQUEST, *PRDR_REQUEST;

typedef struct _RDR_REPLY {
    ULONG64 Id;
    LONG Status;
    ULONG Done;         /* bytes read or written */
    /* RdrOpen: */
    ULONG64 Handle;
    ULONG64 Created, Accessed, Written, Changed;
    ULONG64 Allocation, Size;
    ULONG Action, Attributes;
} RDR_REPLY, *PRDR_REPLY;

#endif
