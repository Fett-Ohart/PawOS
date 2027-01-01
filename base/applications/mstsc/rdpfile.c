/*
 * PROJECT:     PawOS Remote Desktop Connection
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reading and writing .rdp files
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "mstsc.h"

typedef struct _ENTRY
{
    struct _ENTRY *Next;
    WCHAR Type;             /* i = number, s = text, b = bytes, kept as text */
    PWSTR Value;
    WCHAR Key[1];
} ENTRY, *PENTRY;

static PENTRY g_Entries;

/* No real file comes near this; a bigger one isn't a settings file */
#define MAX_FILE    (256 * 1024)

static PWSTR
Copy(PCWSTR Text)
{
    SIZE_T Size = (wcslen(Text) + 1) * sizeof(WCHAR);
    PWSTR New = HeapAlloc(GetProcessHeap(), 0, Size);

    if (New)
        CopyMemory(New, Text, Size);
    return New;
}

static PENTRY
Find(PCWSTR Key)
{
    PENTRY Entry;

    for (Entry = g_Entries; Entry; Entry = Entry->Next)
    {
        if (!_wcsicmp(Entry->Key, Key))
            return Entry;
    }
    return NULL;
}

static VOID
Set(PCWSTR Key, WCHAR Type, PCWSTR Value)
{
    PENTRY Entry = Find(Key), *Last;
    PWSTR New = Copy(Value);

    if (!New)
        return;

    if (!Entry)
    {
        Entry = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                          FIELD_OFFSET(ENTRY, Key) + (wcslen(Key) + 1) * sizeof(WCHAR));
        if (!Entry)
        {
            HeapFree(GetProcessHeap(), 0, New);
            return;
        }
        wcscpy(Entry->Key, Key);
        for (Last = &g_Entries; *Last; Last = &(*Last)->Next);
        *Last = Entry;
    }
    if (Entry->Value)
        HeapFree(GetProcessHeap(), 0, Entry->Value);
    Entry->Value = New;
    Entry->Type = Type;
}

VOID
Rdp_Clear(VOID)
{
    PENTRY Entry;

    while ((Entry = g_Entries))
    {
        g_Entries = Entry->Next;
        HeapFree(GetProcessHeap(), 0, Entry->Value);
        HeapFree(GetProcessHeap(), 0, Entry);
    }
}

INT
Rdp_GetInt(PCWSTR Key, INT Default)
{
    PENTRY Entry = Find(Key);

    return (Entry && Entry->Type == L'i') ? _wtoi(Entry->Value) : Default;
}

VOID
Rdp_SetInt(PCWSTR Key, INT Value)
{
    WCHAR Text[16];

    StringCchPrintfW(Text, ARRAYSIZE(Text), L"%d", Value);
    Set(Key, L'i', Text);
}

PCWSTR
Rdp_GetString(PCWSTR Key)
{
    PENTRY Entry = Find(Key);

    return (Entry && Entry->Type == L's') ? Entry->Value : L"";
}

VOID
Rdp_SetString(PCWSTR Key, PCWSTR Value)
{
    Set(Key, L's', Value);
}

/* UTF-16 with its mark is what Windows writes. Offices also send files in UTF-8 or plain letters. */
static PWSTR
ReadWhole(PCWSTR File)
{
    HANDLE hFile;
    DWORD Size, Read;
    PBYTE Data = NULL;
    PWSTR Result = NULL;
    INT Count;

    hFile = CreateFileW(File, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return NULL;

    Size = GetFileSize(hFile, NULL);
    if (Size <= MAX_FILE)
        Data = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size + 2 * sizeof(WCHAR));
    if (!Data || !ReadFile(hFile, Data, Size, &Read, NULL) || Read != Size)
        goto Done;

    if (Size >= 2 && Data[0] == 0xFF && Data[1] == 0xFE)
    {
        Result = Copy((PWSTR)(Data + 2));
    }
    else
    {
        PCSTR Text = (PCSTR)Data;

        if (Size >= 3 && Data[0] == 0xEF && Data[1] == 0xBB && Data[2] == 0xBF)
            Text += 3;
        Count = MultiByteToWideChar(CP_UTF8, 0, Text, -1, NULL, 0);
        Result = HeapAlloc(GetProcessHeap(), 0, (Count + 1) * sizeof(WCHAR));
        if (Result && !MultiByteToWideChar(CP_UTF8, 0, Text, -1, Result, Count))
            Result[0] = 0;
    }

Done:
    CloseHandle(hFile);
    if (Data)
        HeapFree(GetProcessHeap(), 0, Data);
    return Result;
}

BOOL
Rdp_Load(PCWSTR File)
{
    PWSTR Whole = ReadWhole(File), Line, Next, Type, Value;

    if (!Whole)
        return FALSE;

    for (Line = Whole; Line && *Line; Line = Next)
    {
        Next = wcspbrk(Line, L"\r\n");
        if (Next)
        {
            *Next++ = 0;
            while (*Next == L'\r' || *Next == L'\n')
                ++Next;
        }

        Type = wcschr(Line, L':');
        if (!Type || Type == Line || !Type[1] || Type[2] != L':')
            continue;
        *Type++ = 0;
        Value = Type + 2;
        Set(Line, towlower(*Type), Value);
    }

    HeapFree(GetProcessHeap(), 0, Whole);
    return TRUE;
}

BOOL
Rdp_Save(PCWSTR File)
{
    static const WCHAR Mark = 0xFEFF;
    HANDLE hFile;
    PENTRY Entry;
    WCHAR Type[4] = L": :";
    DWORD Written;
    BOOL Ok;

    hFile = CreateFileW(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;

    Ok = WriteFile(hFile, &Mark, sizeof(Mark), &Written, NULL);
    for (Entry = g_Entries; Entry && Ok; Entry = Entry->Next)
    {
        Type[1] = Entry->Type;
        Ok = WriteFile(hFile, Entry->Key, wcslen(Entry->Key) * sizeof(WCHAR), &Written, NULL) &&
             WriteFile(hFile, Type, 3 * sizeof(WCHAR), &Written, NULL) &&
             WriteFile(hFile, Entry->Value, wcslen(Entry->Value) * sizeof(WCHAR), &Written, NULL) &&
             WriteFile(hFile, L"\r\n", 2 * sizeof(WCHAR), &Written, NULL);
    }
    CloseHandle(hFile);
    return Ok;
}
