/*
 * PROJECT:     PawOS Virtual Disk API
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The functions Wine's virtdisk.dll lacks
 */

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(virtdisk);

/* PawOS can't mount or make virtual disks yet. Programs are linked against
 * these all the same and only call them when somebody wants a virtual disk. */

DWORD WINAPI AddVirtualDiskParent(void *a0, void *a1)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI AttachVirtualDisk(void *a0, void *a1, ULONG a2, ULONG a3, void *a4, void *a5)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI BreakMirrorVirtualDisk(void *a0)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI CompactVirtualDisk(void *a0, ULONG a1, void *a2, void *a3)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI CreateVirtualDisk(void *a0, void *a1, ULONG a2, void *a3, ULONG a4, ULONG a5, void *a6, void *a7, void *a8)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI DeleteVirtualDiskMetadata(void *a0, void *a1)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI EnumerateVirtualDiskMetadata(void *a0, void *a1, void *a2)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI ExpandVirtualDisk(void *a0, ULONG a1, void *a2, void *a3)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI GetVirtualDiskInformation(void *a0, void *a1, void *a2, void *a3)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI GetVirtualDiskMetadata(void *a0, void *a1, void *a2, void *a3)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI GetVirtualDiskOperationProgress(void *a0, void *a1, void *a2)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI GetVirtualDiskPhysicalPath(void *a0, void *a1, void *a2)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI MergeVirtualDisk(void *a0, ULONG a1, void *a2, void *a3)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI MirrorVirtualDisk(void *a0, ULONG a1, void *a2, void *a3)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI ResizeVirtualDisk(void *a0, ULONG a1, void *a2, void *a3)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI SetVirtualDiskInformation(void *a0, void *a1)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI SetVirtualDiskMetadata(void *a0, void *a1, ULONG a2, void *a3)
{
    FIXME("no virtual disks\n");
    return ERROR_NOT_SUPPORTED;
}
