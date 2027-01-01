/*
 * PROJECT:     PawOS Optional Extras
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Gets the files, from a stick or from their makers, and lets in only the ones with the known fingerprint
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Nothing about this PC goes out, not even its version. The servers see an address and the name of a file.
 */

#include "pawextra.h"
#include <wininet.h>
#include <archive.h>
#include <archive_entry.h>

#define STICK_FOLDER L"PawOS Extras"

static BOOL Stopped(const FETCH *Fetch)
{
    return Fetch->Stop && *Fetch->Stop;
}

/* MSYS2 has two doors: one sends people to a mirror near them, the other is the project's own server */
static BYTE *DownloadFrom(const EXTRA *Extra, PCSTR Url, const FETCH *Fetch, BOOL *Wrong);

static BYTE *Download(const EXTRA *Extra, const FETCH *Fetch, BOOL *Wrong)
{
    static const CHAR Mirror[] = "https://mirror.msys2.org/";
    BYTE *Data = DownloadFrom(Extra, Extra->Url, Fetch, Wrong);
    CHAR Other[600];

    if (Data || Stopped(Fetch) || strncmp(Extra->Url, Mirror, sizeof(Mirror) - 1) ||
        FAILED(StringCchPrintfA(Other, _countof(Other), "https://repo.msys2.org/%s", Extra->Url + sizeof(Mirror) - 1)))
        return Data;
    return DownloadFrom(Extra, Other, Fetch, Wrong);
}

/* NULL: no answer. *Wrong: an answer, but not the file from the list */
static BYTE *DownloadFrom(const EXTRA *Extra, PCSTR Url, const FETCH *Fetch, BOOL *Wrong)
{
    const DWORD Flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI |
                        INTERNET_FLAG_NO_AUTH | (!strncmp(Url, "https:", 6) ? INTERNET_FLAG_SECURE : 0);
    DWORD Timeout = 30000, Status = 0, Size = sizeof(Status), Got, Done = 0;
    BYTE *Data = malloc(Extra->PackSize + 1);
    HINTERNET Net, File = NULL;
    BOOL Complete = FALSE;

    *Wrong = FALSE;
    Net = InternetOpenW(L"PawOS", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (Net)
    {
        InternetSetOptionW(Net, INTERNET_OPTION_CONNECT_TIMEOUT, &Timeout, sizeof(Timeout));
        InternetSetOptionW(Net, INTERNET_OPTION_RECEIVE_TIMEOUT, &Timeout, sizeof(Timeout));
        File = InternetOpenUrlA(Net, Url, NULL, 0, Flags, 0);
    }
    if (Data && File && HttpQueryInfoW(File, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &Status, &Size, NULL))
    {
        *Wrong = Status == 404 || Status == 410;
        /* One byte more than expected is enough to know that it's the wrong file */
        while (Status == 200 && !Stopped(Fetch) &&
               InternetReadFile(File, Data + Done, min(65536, Extra->PackSize + 1 - Done), &Got))
        {
            Done += Got;
            if (!Got || Done > Extra->PackSize)
            {
                Complete = TRUE;
                break;
            }
        }
    }
    if (File)
        InternetCloseHandle(File);
    if (Net)
        InternetCloseHandle(Net);
    if (Complete && Done == Extra->PackSize && Sha_Is(Data, Done, Extra->PackSha))
        return Data;
    *Wrong = *Wrong || Complete;
    free(Data);
    return NULL;
}

/* Takes one file out of a package. What it gets has passed Sha_Is() already, both before and after. */
static BYTE *Unpack(const EXTRA *Extra, const BYTE *Pack)
{
    struct archive *Archive = archive_read_new();
    struct archive_entry *Entry;
    BYTE *Data = NULL;
    BOOL Single = !strcmp(Extra->Member, "*");

    if (!Archive)
        return NULL;
    archive_read_support_filter_bzip2(Archive);
    archive_read_support_filter_zstd(Archive);
    if (Single)
        archive_read_support_format_raw(Archive);
    else
        archive_read_support_format_tar(Archive);
    if (archive_read_open_memory(Archive, Pack, Extra->PackSize) == ARCHIVE_OK)
    {
        while (archive_read_next_header(Archive, &Entry) == ARCHIVE_OK)
        {
            PCSTR Name = archive_entry_pathname(Entry);
            SIZE_T Done = 0;

            if (!Single && (!Name || strcmp(Name, Extra->Member)))
                continue;
            Data = malloc(Extra->Size);
            while (Data && Done < Extra->Size)
            {
                la_ssize_t Got = archive_read_data(Archive, Data + Done, Extra->Size - Done);
                if (Got <= 0)
                    break;
                Done += Got;
            }
            if (Data && (Done != Extra->Size || !Sha_Is(Data, Done, Extra->Sha)))
            {
                free(Data);
                Data = NULL;
            }
            break;
        }
    }
    archive_read_free(Archive);
    return Data;
}

/* The file itself, or the package it comes in, or NULL */
static BYTE *FromFolder(const EXTRA *Extra, PCWSTR Folder)
{
    WCHAR Path[MAX_PATH], Target[MAX_PATH], Name[MAX_PATH];
    PCSTR Last = strrchr(Extra->Url, '/');
    BYTE *Data, *Pack;
    UINT i;

    if (!MultiByteToWideChar(CP_UTF8, 0, Extra->Target, -1, Target, _countof(Target)))
        return NULL;
    for (i = 0; i < 2; i++)
    {
        if (!PathCombineW(Path, Folder, i ? L"firmware" : L".") || !PathAppendW(Path, Target))
            continue;
        Data = File_Read(Path, Extra->Size);
        if (Data && Sha_Is(Data, Extra->Size, Extra->Sha))
            return Data;
        free(Data);
    }
    if (!strcmp(Extra->Member, "-") || !Last ||
        !MultiByteToWideChar(CP_UTF8, 0, Last + 1, -1, Name, _countof(Name)) || !PathCombineW(Path, Folder, Name))
        return NULL;
    /* "libstdc%2B%2B": a browser saves it with the real letters */
    Pack = File_Read(Path, Extra->PackSize);
    if (!Pack && SUCCEEDED(UrlUnescapeW(Name, NULL, NULL, URL_UNESCAPE_INPLACE)) && PathCombineW(Path, Folder, Name))
        Pack = File_Read(Path, Extra->PackSize);
    Data = Pack && Sha_Is(Pack, Extra->PackSize, Extra->PackSha) ? Unpack(Extra, Pack) : NULL;
    free(Pack);
    return Data;
}

/* The folder "PawOS Extras" on any drive, stick or disc. No fixed letter: a stick can have any. */
static BYTE *FromDrives(const EXTRA *Extra)
{
    DWORD Drives = GetLogicalDrives();
    WCHAR Folder[] = L"?:\\" STICK_FOLDER;
    BYTE *Data;
    UINT i;

    for (i = 2; i < 26; i++)
    {
        if (!(Drives & (1 << i)))
            continue;
        Folder[0] = L'A' + i;
        if (!PathIsDirectoryW(Folder))
            continue;
        Data = FromFolder(Extra, Folder);
        if (Data)
            return Data;
    }
    return NULL;
}

/* Whole or not at all: a new name first. A file that a program is using right now gets out of the way. */
static BOOL Save(PCWSTR Path, const BYTE *Data, ULONG Size)
{
    WCHAR Folder[MAX_PATH], New[MAX_PATH], Old[MAX_PATH];
    HANDLE File;
    DWORD Written = 0;
    BOOL Done;

    StringCchCopyW(Folder, _countof(Folder), Path);
    PathRemoveFileSpecW(Folder);
    SHCreateDirectoryExW(NULL, Folder, NULL);
    if (FAILED(StringCchPrintfW(New, _countof(New), L"%s.new", Path)))
        return FALSE;
    File = CreateFileW(New, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    Done = WriteFile(File, Data, Size, &Written, NULL) && Written == Size && FlushFileBuffers(File);
    CloseHandle(File);
    if (Done && !MoveFileExW(New, Path, MOVEFILE_REPLACE_EXISTING))
    {
        Done = SUCCEEDED(StringCchPrintfW(Old, _countof(Old), L"%s.%08lx.old", Path, GetTickCount())) &&
               MoveFileExW(Path, Old, 0) && MoveFileExW(New, Path, 0);
        if (Done)
            MoveFileExW(Old, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
    if (!Done)
        DeleteFileW(New);
    return Done;
}

/* As long as they are the same up to the "/" after the server's name */
static BOOL SameServer(PCSTR One, PCSTR Other)
{
    PCSTR Slash = Other ? strstr(Other, "://") : NULL;

    Slash = Slash ? strchr(Slash + 3, '/') : NULL;
    return Slash && !strncmp(One, Other, Slash + 1 - Other);
}

GOT Fetch_Run(FETCH *Fetch)
{
    PCSTR Silent[4] = { NULL };
    UINT SilentCount = 0, k;
    HANDLE Mutex;
    GOT Result = GOT_ALL;
    UINT i, Number = 0, Count, Mode;

    /* One at a time, or the window and the quiet start would get everything twice */
    Mutex = CreateMutexW(NULL, FALSE, L"Global\\PawExtras");
    while (Mutex && WaitForSingleObject(Mutex, 500) == WAIT_TIMEOUT)
    {
        if (Stopped(Fetch))
        {
            CloseHandle(Mutex);
            return GOT_STOPPED;
        }
    }
    Mode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    List_Look();
    Count = List_Missing();

    for (i = 0; i < g_ExtraCount && Result != GOT_NO_ROOM && Result != GOT_STOPPED; i++)
    {
        EXTRA *Extra = &g_Extras[i];
        WCHAR Path[MAX_PATH];
        BYTE *Data, *Pack;
        BOOL Wrong = FALSE, Ask = !Fetch->Folder && !Fetch->Offline;

        if (!Extra->Needed || Extra->Here || (Fetch->OnlyWifi && Extra->Part != PART_WIFI))
            continue;
        if (Stopped(Fetch))
        {
            Result = GOT_STOPPED;
            break;
        }
        Number++;
        if (Fetch->Step)
            Fetch->Step(Fetch->Context, Number, Count);

        Data = Fetch->Folder ? FromFolder(Extra, Fetch->Folder) : FromDrives(Extra);
        /* After a server's first "no answer" its other files would only take half a minute each to say the same */
        for (k = 0; k < SilentCount; k++)
            Ask = Ask && !SameServer(Extra->Url, Silent[k]);
        if (!Data && Ask)
        {
            Pack = Download(Extra, Fetch, &Wrong);
            if (Pack && strcmp(Extra->Member, "-"))
            {
                Data = Unpack(Extra, Pack);
                Wrong = !Data;
                free(Pack);
            }
            else
            {
                Data = Pack;
            }
            if (!Data)
            {
                Result = Stopped(Fetch) ? GOT_STOPPED : Wrong && Result != GOT_OFFLINE ? GOT_BROKEN : GOT_OFFLINE;
                if (!Wrong && SilentCount < _countof(Silent))
                    Silent[SilentCount++] = Extra->Url;
            }
        }
        if (!Data)
            continue;
        if (List_Path(Extra, Path) && Save(Path, Data, Extra->Size))
        {
            Extra->Here = TRUE;
            Fetch->Taken++;
            if (Extra->Part == PART_WIFI)
                Fetch->NewWifi = TRUE;
        }
        else
        {
            Result = GOT_NO_ROOM;
        }
        free(Data);
    }
    if (Result == GOT_ALL && (Fetch->Folder || Fetch->Offline) && !Fetch->Taken)
        Result = GOT_NOTHING;

    SetErrorMode(Mode);
    if (Mutex)
    {
        ReleaseMutex(Mutex);
        CloseHandle(Mutex);
    }
    return Result;
}

VOID Fetch_Remove(VOID)
{
    WCHAR Path[MAX_PATH], Old[MAX_PATH];
    UINT i;

    for (i = 0; i < g_ExtraCount; i++)
    {
        if (g_Extras[i].Part == PART_WIFI || !List_Path(&g_Extras[i], Path))
            continue;
        if (!DeleteFileW(Path) && GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND &&
            SUCCEEDED(StringCchPrintfW(Old, _countof(Old), L"%s.%08lx.old", Path, GetTickCount())) &&
            MoveFileExW(Path, Old, 0))
        {
            MoveFileExW(Old, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
        }
        g_Extras[i].Here = FALSE;
    }
}
