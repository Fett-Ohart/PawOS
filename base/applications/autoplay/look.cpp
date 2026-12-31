/*
 * PROJECT:     PawOS AutoPlay
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Finds out what is on a stick or disc
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * It looks at names only and never opens a file, except autorun.inf on a disc. A stick's autorun.inf is ignored
 * altogether: that is how sticks used to pass on viruses.
 */

#include "precomp.h"

#define MAX_LOOK_MS     2500
#define MAX_NAMES       4000
#define MAX_FOLDERS     400
#define READY_MS        15000

static BOOL IsOneOf(LPCWSTR Name, LPCWSTR List)
{
    LPCWSTR Ext = PathFindExtensionW(Name);
    if (!*Ext)
        return FALSE;
    for (; *List; List += lstrlenW(List) + 1)
        if (!lstrcmpiW(List, Ext))
            return TRUE;
    return FALSE;
}

static BOOL WaitUntilReady(LPCWSTR Root)
{
    DWORD Start = GetTickCount();
    /* A disc needs a while to spin up, a stick to be opened */
    while (!GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL, NULL, 0))
    {
        DWORD Error = GetLastError();
        if (Error == ERROR_UNRECOGNIZED_VOLUME || Error == ERROR_UNRECOGNIZED_MEDIA ||
            GetTickCount() - Start > READY_MS || GetDriveTypeW(Root) == DRIVE_NO_ROOT_DIR)
            return FALSE;
        Sleep(500);
    }
    return TRUE;
}

static void ReadAutorun(LPCWSTR Root, CLook *Found)
{
    WCHAR Inf[MAX_PATH], Open[MAX_PATH], Path[MAX_PATH], Full[MAX_PATH];
    LPWSTR Rest, Name;

    if (GetDriveTypeW(Root) != DRIVE_CDROM)
        return;
    PathCombineW(Inf, Root, L"autorun.inf");
    if (!GetPrivateProfileStringW(L"autorun", L"open", L"", Open, _countof(Open), Inf))
        return;
    PathRemoveBlanksW(Open);
    Rest = PathGetArgsW(Open);
    lstrcpynW(Found->Arguments, Rest, _countof(Found->Arguments));
    if (*Rest)
        *Rest = 0;
    PathRemoveBlanksW(Open);
    PathUnquoteSpacesW(Open);
    for (Name = Open; *Name == L'\\' || *Name == L'/'; Name++)
        ;
    /* Only a program that lies on this very disc */
    if (*Name && !wcschr(Name, L':') && PathCombineW(Path, Root, Name) &&
        GetFullPathNameW(Path, _countof(Full), Full, NULL) < _countof(Full) && !StrCmpNIW(Full, Root, 3) &&
        IsOneOf(Full, L".exe\0") && !PathIsDirectoryW(Full) && PathFileExistsW(Full))
        lstrcpynW(Found->Program, Full, _countof(Found->Program));
}

BOOL Look(LPCWSTR Root, CLook *Found)
{
    static WCHAR s_Folders[MAX_FOLDERS][MAX_PATH];
    DWORD Start, Names = 0;
    INT First = 0, Last = 1, Kinds;
    WCHAR Path[MAX_PATH];

    ZeroMemory(Found, sizeof(*Found));
    Found->Kind = KIND_FILES;
    if (!WaitUntilReady(Root))
        return FALSE;
    ReadAutorun(Root, Found);

    /* Level by level, so that what lies on top is found first */
    lstrcpynW(s_Folders[0], Root, MAX_PATH);
    Start = GetTickCount();
    for (; First < Last && Names < MAX_NAMES && GetTickCount() - Start < MAX_LOOK_MS; First++)
    {
        WIN32_FIND_DATAW Data;
        HANDLE Find;

        if (!PathCombineW(Path, s_Folders[First], L"*"))
            continue;
        Find = FindFirstFileW(Path, &Data);
        if (Find == INVALID_HANDLE_VALUE)
            continue;
        do
        {
            if (Data.cFileName[0] == L'.' || (Data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) ||
                lstrlenW(s_Folders[First]) + lstrlenW(Data.cFileName) + 2 > MAX_PATH ||
                !PathCombineW(Path, s_Folders[First], Data.cFileName))
                continue;
            Names++;
            if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (Last < MAX_FOLDERS && !(Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    lstrcpynW(s_Folders[Last++], Path, MAX_PATH);
            }
            else if (!Found->Picture[0] && IsOneOf(Path, L".jpg\0.jpeg\0.png\0.gif\0.bmp\0.tif\0.tiff\0"))
                lstrcpynW(Found->Picture, Path, MAX_PATH);
            else if (!Found->Music[0] && IsOneOf(Path, L".mp3\0.wma\0.wav\0.ogg\0.flac\0.m4a\0.aac\0.opus\0"))
                lstrcpynW(Found->Music, Path, MAX_PATH);
            else if (!Found->Video[0] && IsOneOf(Path, L".avi\0.mp4\0.mpg\0.mpeg\0.mkv\0.mov\0.wmv\0.m4v\0.webm\0"))
                lstrcpynW(Found->Video, Path, MAX_PATH);
            else if (!Found->Track[0] && !First && IsOneOf(Path, L".cda\0"))
                lstrcpynW(Found->Track, Path, MAX_PATH);
        } while (Names < MAX_NAMES && FindNextFileW(Find, &Data));
        FindClose(Find);
        if (Found->Picture[0] && Found->Music[0] && Found->Video[0])
            break;
    }

    Kinds = !!Found->Picture[0] + !!Found->Music[0] + !!Found->Video[0];
    if (Found->Track[0] && !Kinds)
        Found->Kind = KIND_AUDIOCD;
    else if (Kinds > 1)
        Found->Kind = KIND_MIXED;
    else if (Found->Picture[0])
        Found->Kind = KIND_PICTURES;
    else if (Found->Music[0])
        Found->Kind = KIND_MUSIC;
    else if (Found->Video[0])
        Found->Kind = KIND_VIDEO;
    return TRUE;
}
