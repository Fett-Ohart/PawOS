/*
 * PROJECT:     PawOS user32.dll
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Lets a look bring its own icons
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * A look (theme) may have a file icons.pak beside its .msstyles. It knows the system's icon pictures by a checksum and
 * holds a replacement for each. Whenever a program turns icon data from a file into an icon, that data is looked up here.
 * Pictures that aren't in the file, such as those of other people's programs, stay as they are.
 *
 * media/pawos/icons/make_icons.py --set writes the file:
 *     "PAWICONS", count, 0, count * { checksum (64 bits), offset, size }, sorted by checksum; then the PNG pictures.
 */

#include <user32.h>

WINE_DEFAULT_DEBUG_CHANNEL(icon);

#include <pshpack1.h>
typedef struct _PAK_ENTRY
{
    ULONGLONG Sum;
    DWORD Offset;
    DWORD Size;
} PAK_ENTRY;

typedef struct _PAK_HEADER
{
    CHAR Magic[8];
    DWORD Count;
    DWORD Reserved;
    PAK_ENTRY Entry[ANYSIZE_ARRAY];
} PAK_HEADER;
#include <poppack.h>

#define PAK_HEADER_SIZE FIELD_OFFSET(PAK_HEADER, Entry)
#define PAK_LARGEST_ICON (256 * 1024)

static RTL_SRWLOCK PakLock = RTL_SRWLOCK_INIT;
static const PAK_HEADER *Pak;    /* stays mapped until another look is chosen */
static ULONGLONG PakSize;
static WCHAR PakPath[MAX_PATH];  /* the look's icons.pak, there or not */
static BOOL PakKnown;

/* Finds the file that would belong to the look in use. An empty name means the classic look. */
static VOID
PawIcons_GetPath(_Out_writes_(MAX_PATH) PWSTR Path)
{
    WCHAR Active[4] = L"", Raw[MAX_PATH];
    DWORD Type, Size;
    PWCHAR Slash;
    HKEY hKey;

    Path[0] = UNICODE_NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager",
                      0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return;

    Size = sizeof(Active) - sizeof(WCHAR);
    if (RegQueryValueExW(hKey, L"ThemeActive", NULL, &Type, (PBYTE)Active, &Size) == ERROR_SUCCESS &&
        Type == REG_SZ && Active[0] == L'1')
    {
        Size = sizeof(Raw) - sizeof(WCHAR);
        if (RegQueryValueExW(hKey, L"DllName", NULL, &Type, (PBYTE)Raw, &Size) == ERROR_SUCCESS &&
            (Type == REG_SZ || Type == REG_EXPAND_SZ))
        {
            Raw[Size / sizeof(WCHAR)] = UNICODE_NULL;
            Size = ExpandEnvironmentStringsW(Raw, Path, MAX_PATH);
            Slash = (Size && Size <= MAX_PATH) ? wcsrchr(Path, L'\\') : NULL;
            if (Slash && (Slash - Path) + sizeof("\\icons.pak") <= MAX_PATH)
                wcscpy(Slash, L"\\icons.pak");
            else
                Path[0] = UNICODE_NULL;
        }
    }
    RegCloseKey(hKey);
}

static const PAK_HEADER *
PawIcons_Map(_In_ PCWSTR Path, _Out_ PULONGLONG FileSize)
{
    const PAK_HEADER *View = NULL;
    LARGE_INTEGER Size;
    HANDLE hFile, hMap;

    hFile = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return NULL;

    if (GetFileSizeEx(hFile, &Size) && Size.QuadPart > PAK_HEADER_SIZE && Size.QuadPart < 256 * 1024 * 1024)
    {
        hMap = CreateFileMappingW(hFile, NULL, PAGE_READONLY, 0, 0, NULL);
        if (hMap)
        {
            View = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
            CloseHandle(hMap);
        }
    }
    CloseHandle(hFile);

    if (View && (memcmp(View->Magic, "PAWICONS", 8) != 0 ||
                 View->Count > (Size.QuadPart - PAK_HEADER_SIZE) / sizeof(PAK_ENTRY)))
    {
        WARN("%S is broken\n", Path);
        UnmapViewOfFile(View);
        View = NULL;
    }
    *FileSize = View ? Size.QuadPart : 0;
    return View;
}

/* Opens the file of the look in use. Asks the registry every time, or a program could keep an old icon for good. */
static VOID
PawIcons_Refresh(VOID)
{
    DWORD LastError = GetLastError();
    WCHAR Path[MAX_PATH];

    PawIcons_GetPath(Path);

    RtlAcquireSRWLockExclusive(&PakLock);
    if (!PakKnown || _wcsicmp(Path, PakPath) != 0)
    {
        if (Pak)
            UnmapViewOfFile(Pak);
        Pak = Path[0] ? PawIcons_Map(Path, &PakSize) : NULL;
        wcscpy(PakPath, Path);
    }
    PakKnown = TRUE;
    RtlReleaseSRWLockExclusive(&PakLock);
    SetLastError(LastError);
}

/*
 * Gives a copy of the look's own picture for this icon data, or NULL if it has none.
 * It is a PNG picture. BitsSize is set to its size. The caller frees it with HeapFree.
 */
PBYTE
PawIcons_Find(_In_reads_bytes_(*BitsSize) const BYTE *Bits, _Inout_ PDWORD BitsSize)
{
    ULONGLONG Sum = 0xcbf29ce484222325ULL; /* FNV-1a */
    const PAK_ENTRY *Entry;
    PBYTE Copy = NULL;
    DWORD i, Low, High, Size = *BitsSize;

    if (Size < sizeof(BITMAPINFOHEADER) || Size > PAK_LARGEST_ICON)
        return NULL;

    PawIcons_Refresh();
    if (!Pak)
        return NULL;

    for (i = 0; i < Size; i++)
        Sum = (Sum ^ Bits[i]) * 0x100000001b3ULL;

    RtlAcquireSRWLockShared(&PakLock);
    if (Pak)
    {
        for (Low = 0, High = Pak->Count; Low < High;)
        {
            i = Low + (High - Low) / 2;
            Entry = &Pak->Entry[i];
            if (Entry->Sum < Sum)
                Low = i + 1;
            else if (Entry->Sum > Sum)
                High = i;
            else
            {
                if (Entry->Size && Entry->Size <= PAK_LARGEST_ICON && (ULONGLONG)Entry->Offset + Entry->Size <= PakSize)
                    Copy = HeapAlloc(GetProcessHeap(), 0, Entry->Size);
                if (Copy)
                {
                    memcpy(Copy, (const BYTE *)Pak + Entry->Offset, Entry->Size);
                    *BitsSize = Entry->Size;
                }
                break;
            }
        }
    }
    RtlReleaseSRWLockShared(&PakLock);
    return Copy;
}

/*
 * Shared icons are remembered by the name of their file. With a look that has its own icons that name gets an addition,
 * so that the icons of two looks aren't mixed up. Gives the number of characters added.
 */
DWORD
PawIcons_TagName(_Inout_updates_(Room) PWSTR Name, _In_ DWORD Length, _In_ DWORD Room)
{
    PCWSTR Look, End;
    DWORD Count = 0;

    PawIcons_Refresh();
    RtlAcquireSRWLockShared(&PakLock);
    if (Pak)
    {
        End = wcsrchr(PakPath, L'\\');
        for (Look = End; Look > PakPath && Look[-1] != L'\\'; Look--);
        Count = (DWORD)(End - Look) + 1;
        if (Length + Count < Room)
        {
            Name[Length] = L'|';
            memcpy(Name + Length + 1, Look, (Count - 1) * sizeof(WCHAR));
            Name[Length + Count] = UNICODE_NULL;
        }
        else
            Count = 0;
    }
    RtlReleaseSRWLockShared(&PakLock);
    return Count;
}
