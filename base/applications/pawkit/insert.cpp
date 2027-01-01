/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Notices sticks, cards and discs that go in, and starts autoplay.exe for them
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * A stick brings a new drive letter. A disc or a memory card goes into a drive that has its letter all the time, and
 * nobody tells programs about that, so this asks each of those drives every few seconds if something is in it. That
 * doesn't make the drive spin up. It has a thread of its own because a scratched disc can keep it waiting for long,
 * and no drive is held open in between, so all of them can still be taken out safely.
 */

#include "precomp.h"
#include <winioctl.h>
#include <ntddstor.h>
#include "insert.h"

#define LOOK_MS         2000
#define DISC_EVERY      2           /* discs and cards only every second time */

enum { DRIVE_NOT_THERE, DRIVE_EMPTY, DRIVE_FULL };

static HANDLE OpenDrive(INT i)
{
    WCHAR path[] = { L'\\', L'\\', L'.', L'\\', (WCHAR)(L'A' + i), L':', 0 };
    return CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

/* Count goes up each time something else is put in, so a quick swap is noticed too */
static BOOL HasMedium(INT i, ULONG *Count)
{
    HANDLE h = OpenDrive(i);
    DWORD got;
    *Count = 0;
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_CHECK_VERIFY2, NULL, 0, Count, sizeof(*Count), &got, NULL);
    CloseHandle(h);
    return ok;
}

/* How the drive is plugged in. BusTypeUnknown if it doesn't say */
static STORAGE_BUS_TYPE GetPlug(INT i)
{
    HANDLE h = OpenDrive(i);
    STORAGE_PROPERTY_QUERY query = { StorageDeviceProperty, PropertyStandardQuery };
    BYTE buffer[1024];
    STORAGE_DEVICE_DESCRIPTOR *device = (STORAGE_DEVICE_DESCRIPTOR *)buffer;
    DWORD got;
    if (h == INVALID_HANDLE_VALUE)
        return BusTypeUnknown;
    BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), buffer, sizeof(buffer), &got, NULL) &&
              got >= FIELD_OFFSET(STORAGE_DEVICE_DESCRIPTOR, RawPropertiesLength);
    CloseHandle(h);
    return ok ? device->BusType : BusTypeUnknown;
}

/* Big USB drives call themselves built-in. The plug gives them away */
static BOOL IsOnUsb(INT i)
{
    STORAGE_BUS_TYPE plug = GetPlug(i);
    return plug == BusTypeUsb || plug == BusType1394 || plug == BusTypeSd || plug == BusTypeMmc;
}

/* A mounted .iso file (drivers/storage/pawdisc). Mounting opens its window already, asking as well would be one too many */
static BOOL IsDiscImage(INT i)
{
    return GetPlug(i) == (STORAGE_BUS_TYPE)15 /* BusTypeFileBackedVirtual */;
}

/* The switch that Windows has for administrators: one bit for each kind of drive */
static BOOL IsForbidden(UINT type)
{
    static const HKEY roots[] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER };
    for (UINT i = 0; i < _countof(roots); i++)
    {
        DWORD mask = 0, cb = sizeof(mask);
        if (SHGetValueW(roots[i], L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer",
                        L"NoDriveTypeAutoRun", NULL, &mask, &cb) == ERROR_SUCCESS && (mask & (1 << type)))
            return TRUE;
    }
    return FALSE;
}

static void Arrived(INT i, UINT type)
{
    /* As in XP: hold Shift, and nothing happens */
    if (IsForbidden(type) || GetAsyncKeyState(VK_SHIFT) < 0 || (type == DRIVE_CDROM && IsDiscImage(i)))
        return;
    WCHAR exe[MAX_PATH], drive[] = { (WCHAR)(L'A' + i), L':', 0 };
    GetSystemDirectoryW(exe, _countof(exe));
    PathAppendW(exe, L"autoplay.exe");
    ShellExecuteW(NULL, NULL, exe, drive, NULL, SW_SHOWNORMAL);
}

static DWORD WINAPI InsertThread(PVOID)
{
    BYTE state[26] = { 0 };
    ULONG counts[26] = { 0 };
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    SetErrorMode(SEM_FAILCRITICALERRORS);
    for (DWORD turn = 0;; turn++)
    {
        DWORD letters = GetLogicalDrives();
        /* A: and B: are floppies, they rattle when they are asked */
        for (INT i = 2; i < 26; i++)
        {
            WCHAR root[] = { (WCHAR)(L'A' + i), L':', L'\\', 0 };
            BYTE was = state[i];
            ULONG count = counts[i];
            if (!(letters & (1 << i)))
            {
                state[i] = DRIVE_NOT_THERE;
                continue;
            }
            UINT type = GetDriveTypeW(root);
            if (type == DRIVE_REMOVABLE || type == DRIVE_CDROM)
            {
                if (was != DRIVE_NOT_THERE && turn % DISC_EVERY)
                    continue;
                state[i] = HasMedium(i, &count) ? DRIVE_FULL : DRIVE_EMPTY;
            }
            else if (was == DRIVE_NOT_THERE)
                state[i] = type == DRIVE_FIXED && turn && IsOnUsb(i) ? DRIVE_FULL : DRIVE_EMPTY;
            /* What was in there before the user came isn't news */
            bool full = state[i] == DRIVE_FULL, other = full && (was != DRIVE_FULL || count != counts[i]);
            /* My Computer shows the name of the disc. Whole drives that come and go it notices itself */
            if (turn && was != DRIVE_NOT_THERE && (other || (was == DRIVE_FULL && !full)))
                SHChangeNotify(full ? SHCNE_MEDIAINSERTED : SHCNE_MEDIAREMOVED, SHCNF_PATHW, root, NULL);
            if (turn && other)
                Arrived(i, type);
            counts[i] = count;
        }
        Sleep(LOOK_MS);
    }
}

void Insert_Init()
{
    DWORD id;
    HANDLE h = CreateThread(NULL, 0, InsertThread, NULL, 0, &id);
    if (h)
        CloseHandle(h);
}
