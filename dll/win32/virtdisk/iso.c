/*
 * PROJECT:     PawOS Virtual Disk API
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Windows' calls for mounting ISO images, carried out by pawdisc.sys
 *
 * Written after Microsoft's public documentation of virtdisk.h.
 * The handle a program gets is an open handle on \\.\PawDisc, so CloseHandle
 * works on it and takes the disc out again unless it was to stay.
 */

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "winioctl.h"
#include "ntddstor.h"
#include "initguid.h"
#include "virtdisk.h"
#include "drivers/pawdisc.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(virtdisk);

static DWORD Call(HANDLE Disc, DWORD Code, void *In, DWORD InSize, void *Out, DWORD OutSize)
{
    DWORD n;
    return DeviceIoControl(Disc, Code, In, InSize, Out, OutSize, &n, NULL) ? ERROR_SUCCESS : GetLastError();
}

static HANDLE OpenDoor(void)
{
    return CreateFileW(PAWDISC_DEVICE, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

static PAWDISC_ABOUT *NewAbout(void)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(PAWDISC_ABOUT));
}

static DWORD Ask(HANDLE Disc, PAWDISC_ABOUT **About)
{
    DWORD e;
    if (!(*About = NewAbout())) return ERROR_NOT_ENOUGH_MEMORY;
    e = Call(Disc, IOCTL_PAWDISC_QUERY, NULL, 0, *About, sizeof(**About));
    if (e) HeapFree(GetProcessHeap(), 0, *About);
    return e;
}

static BOOL ReadAt(HANDLE File, ULONGLONG At, void *To, DWORD Size)
{
    LARGE_INTEGER i;
    DWORD n;
    i.QuadPart = At;
    return SetFilePointerEx(File, i, NULL, FILE_BEGIN) && ReadFile(File, To, Size, &n, NULL) && n == Size;
}

/* Discs start to describe themselves in sector 16: CD001 is ISO 9660, NSR02 and NSR03 are UDF */
static BOOL IsDisc(HANDLE File)
{
    char s[8];
    DWORD i;
    for (i = 16; i < 64; i++)
    {
        if (!ReadAt(File, (ULONGLONG)i * 2048, s, sizeof(s))) return FALSE;
        if (!memcmp(s + 1, "CD001", 5) || !memcmp(s + 1, "NSR02", 5) || !memcmp(s + 1, "NSR03", 5)) return TRUE;
        if (memcmp(s + 1, "BEA01", 5)) return FALSE;
    }
    return FALSE;
}

static BOOL IsHardDisk(HANDLE File)
{
    char s[8];
    LARGE_INTEGER Size;
    if (ReadAt(File, 0, s, sizeof(s)) && (!memcmp(s, "vhdxfile", 8) || !memcmp(s, "conectix", 8))) return TRUE;
    return GetFileSizeEx(File, &Size) && Size.QuadPart > 512 && ReadAt(File, Size.QuadPart - 512, s, sizeof(s)) && !memcmp(s, "conectix", 8);
}

DWORD WINAPI OpenVirtualDisk(VIRTUAL_STORAGE_TYPE *type, const WCHAR *path, VIRTUAL_DISK_ACCESS_MASK mask, OPEN_VIRTUAL_DISK_FLAG flags,
                             OPEN_VIRTUAL_DISK_PARAMETERS *param, HANDLE *handle)
{
    PAWDISC_OPEN *o;
    HANDLE File, Door;
    DWORD e, n;

    TRACE("(%p, %s, 0x%x, 0x%x, %p, %p)\n", type, wine_dbgstr_w(path), mask, flags, param, handle);

    if (!type || !path || !handle || (mask & ~VIRTUAL_DISK_ACCESS_ALL) || (flags & ~0x3FF)) return ERROR_INVALID_PARAMETER;
    if (param && (param->Version < OPEN_VIRTUAL_DISK_VERSION_1 || param->Version > OPEN_VIRTUAL_DISK_VERSION_3)) return ERROR_INVALID_PARAMETER;
    if (type->DeviceId != VIRTUAL_STORAGE_TYPE_DEVICE_ISO && type->DeviceId != VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN) return ERROR_VIRTDISK_PROVIDER_NOT_FOUND;

    File = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE) return GetLastError();
    if (!IsDisc(File))
    {
        e = type->DeviceId == VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN && IsHardDisk(File) ? ERROR_VIRTDISK_PROVIDER_NOT_FOUND : ERROR_FILE_CORRUPT;
        CloseHandle(File);
        return e;
    }

    o = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*o));
    if (!o) { CloseHandle(File); return ERROR_NOT_ENOUGH_MEMORY; }
    o->File = (ULONG_PTR)File;
    n = GetFullPathNameW(path, PAWDISC_MAX_PATH, o->Path, NULL);
    if (!n || n >= PAWDISC_MAX_PATH) e = ERROR_FILENAME_EXCED_RANGE;
    else if ((Door = OpenDoor()) == INVALID_HANDLE_VALUE) e = GetLastError();
    else
    {
        e = Call(Door, IOCTL_PAWDISC_OPEN, o, sizeof(*o), NULL, 0);
        if (e) CloseHandle(Door);
        else *handle = Door;
    }
    HeapFree(GetProcessHeap(), 0, o);
    CloseHandle(File); /* the driver has a handle of its own now */
    return e;
}

/* The letter of \\.\CdRomN, or 0 */
static WCHAR Letter(DWORD Number)
{
    WCHAR Want[32], Have[MAX_PATH], Drive[3] = L"A:";
    wsprintfW(Want, L"\\Device\\CdRom%u", Number);
    for (; *Drive <= 'Z'; ++*Drive)
        if (QueryDosDeviceW(Drive, Have, MAX_PATH) && !lstrcmpiW(Have, Want)) return *Drive;
    return 0;
}

DWORD WINAPI AttachVirtualDisk(HANDLE handle, PSECURITY_DESCRIPTOR descriptor, ATTACH_VIRTUAL_DISK_FLAG flags,
                               ULONG specific_flags, ATTACH_VIRTUAL_DISK_PARAMETERS *param, OVERLAPPED *overlapped)
{
    ULONG f = 0, i;
    PAWDISC_ABOUT *a;
    DWORD e, Number = PAWDISC_NO_NUMBER;

    TRACE("(%p, %p, 0x%x, 0x%x, %p, %p)\n", handle, descriptor, flags, specific_flags, param, overlapped);

    if (param && param->Version != ATTACH_VIRTUAL_DISK_VERSION_1 && param->Version != 2) return ERROR_INVALID_PARAMETER;
    if (flags & ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME) f |= PAWDISC_PERMANENT;
    if (flags & ATTACH_VIRTUAL_DISK_FLAG_NO_DRIVE_LETTER) f |= PAWDISC_NO_LETTER;
    e = Call(handle, IOCTL_PAWDISC_ATTACH, &f, sizeof(f), NULL, 0);
    if (e) return e;

    /* Plug and play finds the drive now. Programs want to use it as soon as we return */
    for (i = 0; i < 600; i++)
    {
        e = Ask(handle, &a);
        if (e) break;
        Number = a->Number;
        if (!a->Attached) e = ERROR_NOT_READY; /* somebody was quicker and ejected it */
        HeapFree(GetProcessHeap(), 0, a);
        if (e || Number != PAWDISC_NO_NUMBER) break;
        Sleep(50);
    }
    if (!e && Number == PAWDISC_NO_NUMBER) e = ERROR_TIMEOUT;
    if (e)
    {
        Call(handle, IOCTL_PAWDISC_DETACH, NULL, 0, NULL, 0);
        return e;
    }
    if (f & PAWDISC_NO_LETTER) for (i = 0; i < 40; i++)
    {
        WCHAR Root[4] = L"?:\\";
        if ((Root[0] = Letter(Number))) { DeleteVolumeMountPointW(Root); break; }
        Sleep(50);
    }
    if (overlapped) /* done already, for whoever waits for it all the same */
    {
        overlapped->Internal = overlapped->InternalHigh = 0;
        if (overlapped->hEvent) SetEvent(overlapped->hEvent);
    }
    return ERROR_SUCCESS;
}

DWORD WINAPI DetachVirtualDisk(HANDLE handle, DETACH_VIRTUAL_DISK_FLAG flags, ULONG specific_flags)
{
    DWORD e;

    TRACE("(%p, 0x%x, %u)\n", handle, flags, specific_flags);

    if (flags) return ERROR_INVALID_PARAMETER;
    e = Call(handle, IOCTL_PAWDISC_DETACH, NULL, 0, NULL, 0);
    return e == ERROR_NOT_FOUND ? ERROR_NOT_READY : e;
}

static DWORD GiveText(const WCHAR *Text, ULONG Bytes, ULONG *Size, WCHAR *To)
{
    ULONG Room = *Size;
    *Size = Bytes;
    if (Room < Bytes) return ERROR_INSUFFICIENT_BUFFER;
    if (!To) return ERROR_INVALID_PARAMETER;
    memcpy(To, Text, Bytes);
    return ERROR_SUCCESS;
}

static ULONG DeviceName(WCHAR *s, ULONG Number)
{
    return wsprintfW(s, L"\\\\.\\CDROM%u", Number);
}

DWORD WINAPI GetVirtualDiskPhysicalPath(HANDLE handle, ULONG *size, WCHAR *path)
{
    PAWDISC_ABOUT *a;
    WCHAR s[32];
    DWORD e;

    TRACE("(%p, %p, %p)\n", handle, size, path);

    if (!size) return ERROR_INVALID_PARAMETER;
    if ((e = Ask(handle, &a))) return e;
    if (!a->Attached || a->Number == PAWDISC_NO_NUMBER) e = ERROR_DEV_NOT_EXIST;
    else e = GiveText(s, (DeviceName(s, a->Number) + 1) * sizeof(WCHAR), size, path);
    HeapFree(GetProcessHeap(), 0, a);
    return e;
}

DWORD WINAPI GetAllAttachedVirtualDiskPhysicalPaths(ULONG *size, WCHAR *paths)
{
    WCHAR s[PAWDISC_MAX_DISCS * 20 + 1];
    ULONG n = 0, Slot = 0;
    HANDLE Door;
    PAWDISC_ABOUT *a;

    TRACE("(%p, %p)\n", size, paths);

    if (!size) return ERROR_INVALID_PARAMETER;
    Door = OpenDoor();
    a = NewAbout();
    if (Door != INVALID_HANDLE_VALUE && a) while (!Call(Door, IOCTL_PAWDISC_NEXT, &Slot, sizeof(Slot), a, sizeof(*a)))
    {
        if (a->Number != PAWDISC_NO_NUMBER) n += DeviceName(s + n, a->Number) + 1;
        Slot = a->Slot + 1;
    }
    HeapFree(GetProcessHeap(), 0, a);
    if (Door != INVALID_HANDLE_VALUE) CloseHandle(Door);
    s[n++] = 0;
    return GiveText(s, n * sizeof(WCHAR), size, paths);
}

DWORD WINAPI GetVirtualDiskInformation(HANDLE handle, ULONG *size, GET_VIRTUAL_DISK_INFO *info, ULONG *used)
{
    PAWDISC_ABOUT *a;
    DWORD e;

    TRACE("(%p, %p, %p, %p)\n", handle, size, info, used);

    if (!size || !info || *size < sizeof(*info)) return ERROR_INVALID_PARAMETER;
    if ((e = Ask(handle, &a))) return e;
    switch (info->Version)
    {
    case GET_VIRTUAL_DISK_INFO_SIZE:
        info->Size.VirtualSize = info->Size.PhysicalSize = a->Size;
        info->Size.BlockSize = 0;
        info->Size.SectorSize = 2048;
        break;
    case GET_VIRTUAL_DISK_INFO_VIRTUAL_STORAGE_TYPE:
        info->VirtualStorageType.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_ISO;
        info->VirtualStorageType.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT;
        break;
    case GET_VIRTUAL_DISK_INFO_IS_LOADED:
        info->IsLoaded = !!a->Attached;
        break;
    default: /* the rest is about virtual hard disks */
        e = ERROR_NOT_SUPPORTED;
    }
    HeapFree(GetProcessHeap(), 0, a);
    if (!e && used) *used = sizeof(*info);
    return e;
}

DWORD WINAPI GetVirtualDiskOperationProgress(HANDLE handle, OVERLAPPED *overlapped, VIRTUAL_DISK_PROGRESS *progress)
{
    if (!progress) return ERROR_INVALID_PARAMETER;
    progress->OperationStatus = ERROR_SUCCESS; /* nothing here takes long */
    progress->CurrentValue = progress->CompletionValue = 1;
    return ERROR_SUCCESS;
}

DWORD WINAPI GetStorageDependencyInformation(HANDLE obj, GET_STORAGE_DEPENDENCY_FLAG flags, ULONG size, STORAGE_DEPENDENCY_INFO *info, ULONG *used)
{
    const ULONG Head = 2 * sizeof(ULONG); /* the entries start here, in both versions */
    WCHAR Device[32], Root[MAX_PATH] = L"", Volume[MAX_PATH] = L"";
    const WCHAR *Rest;
    STORAGE_DEVICE_NUMBER n;
    PAWDISC_ABOUT *a = NULL;
    HANDLE Door;
    ULONG Slot = 0, Need = Head;
    BOOL Found = FALSE;

    TRACE("(%p, 0x%x, %u, %p, %p)\n", obj, flags, size, info, used);

    if (!info || size < Head) { if (used) *used = Head; return info && size ? ERROR_INSUFFICIENT_BUFFER : ERROR_INVALID_PARAMETER; }
    if (info->Version != STORAGE_DEPENDENCY_INFO_VERSION_1 && info->Version != STORAGE_DEPENDENCY_INFO_VERSION_2) return ERROR_INVALID_PARAMETER;

    if (!Call(obj, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &n, sizeof(n)) && (n.DeviceType == FILE_DEVICE_CD_ROM || n.DeviceType == FILE_DEVICE_DVD) &&
        (Door = OpenDoor()) != INVALID_HANDLE_VALUE)
    {
        a = NewAbout();
        while (a && !Found && !Call(Door, IOCTL_PAWDISC_NEXT, &Slot, sizeof(Slot), a, sizeof(*a)))
        {
            Found = a->Number == n.DeviceNumber;
            Slot = a->Slot + 1;
        }
        CloseHandle(Door);
    }

    if (Found)
    {
        DEPENDENT_DISK_FLAG f = DEPENDENT_DISK_FLAG_READ_ONLY | DEPENDENT_DISK_FLAG_FULLY_ALLOCATED |
            (a->Flags & PAWDISC_PERMANENT ? DEPENDENT_DISK_FLAG_PERMANENT_LIFETIME : 0) | (a->Flags & PAWDISC_NO_LETTER ? DEPENDENT_DISK_FLAG_NO_DRIVE_LETTER : 0);
        VIRTUAL_STORAGE_TYPE Iso = { VIRTUAL_STORAGE_TYPE_DEVICE_ISO, VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT };

        if (info->Version == STORAGE_DEPENDENCY_INFO_VERSION_1)
        {
            STORAGE_DEPENDENCY_INFO_TYPE_1 *t = (void *)((BYTE *)info + Head);
            Need += sizeof(*t);
            if (size >= Need) { t->DependencyTypeFlags = f; t->ProviderSpecificFlags = 0; t->VirtualStorageType = Iso; }
        }
        else
        {
            STORAGE_DEPENDENCY_INFO_TYPE_2 *t = (void *)((BYTE *)info + Head);
            ULONG l[3];
            WCHAR *s;

            if (GetVolumePathNameW(a->Path, Root, MAX_PATH)) GetVolumeNameForVolumeMountPointW(Root, Volume, MAX_PATH);
            Rest = a->Path + (lstrlenW(Root) ? lstrlenW(Root) - 1 : 0); /* keeps the backslash */
            l[0] = (DeviceName(Device, a->Number) + 1) * sizeof(WCHAR);
            l[1] = (lstrlenW(Volume) + 1) * sizeof(WCHAR);
            l[2] = (lstrlenW(Rest) + 1) * sizeof(WCHAR);
            Need += sizeof(*t) + l[0] + l[1] + l[2] + sizeof(WCHAR);
            if (size >= Need)
            {
                s = (WCHAR *)(t + 1);
                t->DependencyTypeFlags = f;
                t->ProviderSpecificFlags = 0;
                t->VirtualStorageType = Iso;
                t->AncestorLevel = 1;
                t->DependencyDeviceName = memcpy(s, Device, l[0]); s += l[0] / sizeof(WCHAR);
                t->HostVolumeName = memcpy(s, Volume, l[1]); s += l[1] / sizeof(WCHAR);
                t->DependentVolumeRelativePath = memcpy(s, Rest, l[2]); s += l[2] / sizeof(WCHAR);
                t->DependentVolumeName = s;
                *s = 0;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, a);
    if (used) *used = Need;
    if (size < Need) return ERROR_INSUFFICIENT_BUFFER;
    info->NumberEntries = Found;
    return ERROR_SUCCESS;
}
