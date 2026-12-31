/*
 * PROJECT:     ReactOS File System Recognizer
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     exFAT Recognizer (big USB sticks and SD cards)
 */

/* INCLUDES *****************************************************************/

#include "fs_rec.h"

#define NDEBUG
#include <debug.h>

/* FUNCTIONS ****************************************************************/

NTSTATUS
NTAPI
FsRecExfatFsControl(IN PDEVICE_OBJECT DeviceObject,
                    IN PIRP Irp)
{
    PIO_STACK_LOCATION Stack;
    NTSTATUS Status;
    PUCHAR Boot = NULL;
    ULONG SectorSize;
    LARGE_INTEGER Offset;
    BOOLEAN DeviceError = FALSE;
    PAGED_CODE();

    /* Get the I/O Stack and check the function type */
    Stack = IoGetCurrentIrpStackLocation(Irp);
    switch (Stack->MinorFunction)
    {
        case IRP_MN_MOUNT_VOLUME:

            /* Assume failure */
            Status = STATUS_UNRECOGNIZED_VOLUME;

            if (FsRecGetDeviceSectorSize(Stack->Parameters.MountVolume.DeviceObject, &SectorSize))
            {
                /* Read the boot sector: a jump, the name, and the usual two bytes at the end */
                Offset.QuadPart = 0;
                if (FsRecReadBlock(Stack->Parameters.MountVolume.DeviceObject,
                                   &Offset,
                                   512,
                                   SectorSize,
                                   (PVOID)&Boot,
                                   &DeviceError))
                {
                    if (RtlEqualMemory(Boot + 3, "EXFAT   ", 8) &&
                        Boot[510] == 0x55 && Boot[511] == 0xAA)
                    {
                        Status = STATUS_FS_DRIVER_REQUIRED;
                    }
                }
                if (Boot) ExFreePool(Boot);
            }
            break;

        case IRP_MN_LOAD_FILE_SYSTEM:

            /* Load the file system */
            Status = FsRecLoadFileSystem(DeviceObject,
                                         L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\exfat");
            break;

        default:

            /* Invalid request */
            Status = STATUS_INVALID_DEVICE_REQUEST;
    }

    return Status;
}
