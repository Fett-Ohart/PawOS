/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     "Mount" in the right-click menu of an ISO file: makes it a drive and opens that
 *
 * Only uses Windows' own calls (virtdisk.dll). Ejecting is the normal Eject of the drive.
 */

#include <windows.h>
#include <shellapi.h>
#include <initguid.h>
#include <virtdisk.h>

#include "resource.h"

static BOOL Quiet;

static int Say(UINT Id, const WCHAR *File, DWORD Error, UINT Icon)
{
    WCHAR Format[600], Title[80], Number[16], *s = NULL;
    DWORD_PTR Parts[2] = { (DWORD_PTR)File, (DWORD_PTR)Number };

    if (Quiet) return Error;
    wsprintfW(Number, Error > 0xFFFF ? L"0x%08X" : L"%u", Error);
    LoadStringW(NULL, IDS_TITLE, Title, ARRAYSIZE(Title));
    LoadStringW(NULL, Id, Format, ARRAYSIZE(Format));
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY, Format, 0, 0, (WCHAR *)&s, 0, (va_list *)Parts);
    MessageBoxW(NULL, s ? s : Format, Title, MB_OK | MB_SETFOREGROUND | Icon);
    LocalFree(s);
    return Error;
}

static int SayError(const WCHAR *File, DWORD Error)
{
    UINT Id = IDS_FAILED;
    switch (Error)
    {
    case ERROR_FILE_CORRUPT: case ERROR_FILE_INVALID:       Id = IDS_NO_DISC; break;
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND:   Id = IDS_NOT_FOUND; break;
    case ERROR_ACCESS_DENIED:                               Id = IDS_NO_ACCESS; break;
    case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: Id = IDS_IN_USE; break;
    case ERROR_NOT_READY: case ERROR_SERVICE_DISABLED:      Id = IDS_NO_DRIVER; break;
    }
    return Say(Id, File, Error, MB_ICONWARNING);
}

/* \\.\CDROM1 -> E */
static WCHAR FindLetter(const WCHAR *Path)
{
    WCHAR Want[64], Have[MAX_PATH], Drive[3] = L"A:";

    wsprintfW(Want, L"\\Device\\%s", Path + 4);
    for (; *Drive <= 'Z'; ++*Drive)
        if (QueryDosDeviceW(Drive, Have, ARRAYSIZE(Have)) && !lstrcmpiW(Have, Want)) return *Drive;
    return 0;
}

/*
 * A download that stopped halfway. It would mount, and then files on it can't be read.
 * The disc says how long it is, give or take the empty end that some programs leave out.
 */
static BOOL IsCutOff(const WCHAR *File)
{
    BYTE b[2048];
    LARGE_INTEGER Size, At;
    BOOL Cut = FALSE;
    DWORD Got;
    int i;
    HANDLE h = CreateFileW(File, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);

    if (h == INVALID_HANDLE_VALUE) return FALSE;
    if (GetFileSizeEx(h, &Size))
    {
        for (i = 16; i < 32; i++)
        {
            At.QuadPart = i * 2048;
            if (!SetFilePointerEx(h, At, NULL, FILE_BEGIN) || !ReadFile(h, b, sizeof(b), &Got, NULL) || Got != sizeof(b)) break;
            if (memcmp(b + 1, "CD001", 5) || b[0] == 255) break;
            if (b[0] != 1) continue;
            At.QuadPart = (LONGLONG)*(DWORD UNALIGNED *)(b + 80) * *(WORD UNALIGNED *)(b + 128);
            Cut = Size.QuadPart + 300 * 2048 < At.QuadPart;
            break;
        }
    }
    CloseHandle(h);
    return Cut;
}

static int Mount(HANDLE Disc, const WCHAR *File)
{
    WCHAR Path[40], Root[4] = L"?:\\";
    ULONG Size = sizeof(Path), i;
    DWORD e;

    /* A second double-click just opens the drive again */
    if (GetVirtualDiskPhysicalPath(Disc, &Size, Path))
    {
        e = AttachVirtualDisk(Disc, NULL, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY | ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME, 0, NULL, NULL);
        if (e && e != ERROR_SHARING_VIOLATION) return SayError(File, e); /* somebody else is mounting it right now: fine */
        for (i = 0; i < 200; i++)
        {
            Size = sizeof(Path);
            e = GetVirtualDiskPhysicalPath(Disc, &Size, Path);
            if (!e) break;
            Sleep(50);
        }
        if (e) return SayError(File, e);
    }
    for (i = 0; i < 200 && !(Root[0] = FindLetter(Path)); i++) Sleep(50);
    if (!Root[0]) return Say(IDS_NO_LETTER, File, ERROR_NO_MORE_DEVICES, MB_ICONWARNING);
    /* "open" and not the default, or a disc with an autorun.inf would start its installer */
    if (!Quiet) ShellExecuteW(NULL, L"open", Root, NULL, NULL, SW_SHOWNORMAL);
    return 0;
}

int WINAPI wWinMain(HINSTANCE Instance, HINSTANCE Before, LPWSTR Line, int Show)
{
    VIRTUAL_STORAGE_TYPE Type = { VIRTUAL_STORAGE_TYPE_DEVICE_ISO, VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT };
    const WCHAR *File = NULL;
    BOOL Eject = FALSE;
    HANDLE Disc;
    HCURSOR Old;
    WCHAR **a;
    int n, i;
    DWORD e;

    a = CommandLineToArgvW(GetCommandLineW(), &n);
    for (i = 1; a && i < n; i++)
    {
        if (!lstrcmpiW(a[i], L"/quiet")) Quiet = TRUE;
        else if (!lstrcmpiW(a[i], L"/eject")) Eject = TRUE;
        else File = a[i];
    }
    if (!File) { Say(IDS_USAGE, NULL, 0, MB_ICONINFORMATION); return ERROR_INVALID_PARAMETER; }

    Old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    e = OpenVirtualDisk(&Type, File, VIRTUAL_DISK_ACCESS_READ, OPEN_VIRTUAL_DISK_FLAG_NONE, NULL, &Disc);
    if (e)
    {
        /* no driver looks like a missing file, so ask again whether the file is there */
        if (e == ERROR_FILE_NOT_FOUND && GetFileAttributesW(File) != INVALID_FILE_ATTRIBUTES) e = ERROR_NOT_READY;
        return SayError(File, e);
    }
    if (!Eject && IsCutOff(File)) e = SayError(File, ERROR_FILE_CORRUPT);
    else if (!Eject) e = Mount(Disc, File);
    else
    {
        e = DetachVirtualDisk(Disc, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
        if (e) Say(e == ERROR_NOT_READY ? IDS_NOT_IN : IDS_FAILED, File, e, MB_ICONWARNING);
    }
    CloseHandle(Disc);
    SetCursor(Old);
    return e;
}
