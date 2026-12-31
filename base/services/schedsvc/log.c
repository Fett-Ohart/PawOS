/*
 * PROJECT:     PawOS task service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The diary, SchedLgU.Txt in the Windows folder as in Windows XP
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(schedsvc);

#define MAX_LOG     (64 * 1024)

/* When the file is full, its older half goes */
static void
Shorten(HANDLE File)
{
    PWSTR Buffer, Start;
    DWORD Size = GetFileSize(File, NULL), Read, Written;

    if (Size == INVALID_FILE_SIZE || Size < MAX_LOG || Size > 16 * MAX_LOG)
    {
        if (Size != INVALID_FILE_SIZE && Size > 16 * MAX_LOG)
        {
            SetFilePointer(File, 0, NULL, FILE_BEGIN);
            SetEndOfFile(File);
        }
        return;
    }
    Buffer = TaskMem_Alloc(Size + sizeof(WCHAR));
    if (!Buffer)
        return;
    SetFilePointer(File, 0, NULL, FILE_BEGIN);
    if (ReadFile(File, Buffer, Size, &Read, NULL) && Read == Size)
    {
        Start = wcschr(Buffer + Size / 2 / sizeof(WCHAR), L'\n');
        if (Start)
        {
            SetFilePointer(File, sizeof(WCHAR), NULL, FILE_BEGIN);
            WriteFile(File, Start + 1, (DWORD)(wcslen(Start + 1) * sizeof(WCHAR)), &Written, NULL);
            SetEndOfFile(File);
        }
    }
    TaskMem_Free(Buffer);
}

void
LogLine(PCWSTR Path, PCWSTR Format, ...)
{
    static const WCHAR Bom = 0xFEFF;
    WCHAR FileName[MAX_PATH], Text[600], Date[40], Time[40], Line[800];
    SYSTEMTIME Now;
    HANDLE File;
    DWORD Written;
    va_list Args;

    va_start(Args, Format);
    StringCchVPrintfW(Text, _countof(Text), Format, Args);
    va_end(Args);
    TRACE("%S: %S\n", Path, Text);

    GetLocalTime(&Now);
    GetDateFormatW(LOCALE_SYSTEM_DEFAULT, DATE_SHORTDATE, &Now, NULL, Date, _countof(Date));
    GetTimeFormatW(LOCALE_SYSTEM_DEFAULT, 0, &Now, NULL, Time, _countof(Time));
    StringCchPrintfW(Line, _countof(Line), L"%s %s  \"%s\"  %s\r\n", Date, Time, Path + (*Path == L'\\'), Text);

    GetWindowsDirectoryW(FileName, _countof(FileName));
    StringCchCatW(FileName, _countof(FileName), L"\\SchedLgU.Txt");
    File = CreateFileW(FileName, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return;
    if (!GetFileSize(File, NULL))
        WriteFile(File, &Bom, sizeof(Bom), &Written, NULL);
    Shorten(File);
    SetFilePointer(File, 0, NULL, FILE_END);
    WriteFile(File, Line, (DWORD)(wcslen(Line) * sizeof(WCHAR)), &Written, NULL);
    CloseHandle(File);
}
