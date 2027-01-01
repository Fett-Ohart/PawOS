/*
 * PROJECT:     PawOS systeminfo
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     About this PC, as text
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <stdarg.h>
#include <stdlib.h>
#include <winsock2.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winuser.h>
#include <iphlpapi.h>
#include <conutils.h>

static VOID
Line(PCWSTR Name, PCWSTR Value)
{
    ConPrintf(StdOut, L"%-28ls%ls\n", Name, Value && *Value ? Value : L"(not known)");
}

static PWSTR
Read(PCWSTR Key, PCWSTR Name, PWSTR Text, DWORD Count)
{
    DWORD Size = (Count - 1) * sizeof(WCHAR), Type;
    HKEY hKey;

    ZeroMemory(Text, Count * sizeof(WCHAR));
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Key, 0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(hKey, Name, NULL, &Type, (PBYTE)Text, &Size) != ERROR_SUCCESS || (Type != REG_SZ && Type != REG_MULTI_SZ))
            *Text = 0;
        RegCloseKey(hKey);
    }
    return Text;
}

/* What the maker wrote into the firmware's own description of the PC */
typedef struct { BYTE Method, Major, Minor, Dmi; DWORD Length; BYTE Data[1]; } FIRMWARE;

static VOID
Firmware(const FIRMWARE *Table, BYTE Type, BYTE Field, PWSTR Text, DWORD Count)
{
    const BYTE *p = Table->Data, *End = p + Table->Length, *q;
    BYTE Number;

    *Text = 0;
    while (p + 4 <= End && p[1] >= 4)
    {
        q = p + p[1];
        Number = p[0] == Type && Field < p[1] && p + Field < End ? p[Field] : 0;
        /* The texts follow, each with a zero at the end, and one more zero after the last */
        while (q < End && *q)
        {
            DWORD Length = (DWORD)strnlen((const char *)q, End - q);

            if (Number && !--Number)
            {
                Text[MultiByteToWideChar(CP_ACP, 0, (const char *)q, min(Length, Count - 1), Text, Count - 1)] = 0;
                return;
            }
            q += Length + 1;
        }
        if (p[0] == 127)
            return;
        p = q + (q == p + p[1] ? 2 : 1);
    }
}

int
wmain(int argc, WCHAR *argv[])
{
    static const WCHAR Nt[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    static const WCHAR Cpu[] = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
    WCHAR a[300], b[300], Date[64], Text[1000];
    FIRMWARE *Table;
    MEMORYSTATUSEX Memory = { sizeof(Memory) };
    IP_ADAPTER_INFO *Adapters, *p;
    SYSTEM_INFO System;
    ULONGLONG Up = GetTickCount64() / 1000;
    ULONG Size = 0;
    DWORD Count = _countof(a);

    ConInitStdStreams();
    if (argc > 1)
    {
        ConPuts(StdOut, L"About this PC, as text. It takes no options.\n");
        return wcscmp(argv[1], L"/?") ? 1 : 0;
    }

    Line(L"Host Name:", GetComputerNameW(a, &Count) ? a : NULL);
    Line(L"OS Name:", Read(Nt, L"ProductName", a, _countof(a)));
    wsprintfW(Text, L"%s, build %s", Read(Nt, L"CurrentVersion", a, _countof(a)), Read(Nt, L"CurrentBuildNumber", b, _countof(b)));
    Line(L"OS Version:", Text);
    Line(L"Build:", Read(Nt, L"BuildLab", a, _countof(a)));
    wsprintfW(Text, L"%lu days, %lu hours, %lu minutes", (DWORD)(Up / 86400), (DWORD)(Up / 3600 % 24), (DWORD)(Up / 60 % 60));
    Line(L"Running for:", Text);

    Size = GetSystemFirmwareTable('RSMB', 0, NULL, 0);
    Table = Size > sizeof(*Table) ? calloc(1, Size + 1) : NULL;
    if (Table && GetSystemFirmwareTable('RSMB', 0, Table, Size) && Table->Length <= Size - FIELD_OFFSET(FIRMWARE, Data))
    {
        Firmware(Table, 1, 4, a, _countof(a));
        Line(L"System Manufacturer:", a);
        Firmware(Table, 1, 5, a, _countof(a));
        Line(L"System Model:", a);
        Firmware(Table, 2, 5, a, _countof(a));
        Line(L"Board:", a);
        Firmware(Table, 0, 4, a, _countof(a));
        Firmware(Table, 0, 5, b, _countof(b));
        Firmware(Table, 0, 8, Date, _countof(Date));
        wsprintfW(Text, L"%s %s, %s", a, b, Date);
        Line(L"BIOS Version:", Text);
    }
    free(Table);
    Size = 0;

    GetNativeSystemInfo(&System);
    Line(L"Processor:", Read(Cpu, L"ProcessorNameString", a, _countof(a)));
    wsprintfW(Text, L"%lu", System.dwNumberOfProcessors);
    Line(L"Logical Processors:", Text);
    Line(L"System Type:", System.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ? L"64-bit" : L"32-bit");

    if (GlobalMemoryStatusEx(&Memory))
    {
        wsprintfW(Text, L"%lu MB, %lu MB free", (DWORD)(Memory.ullTotalPhys >> 20), (DWORD)(Memory.ullAvailPhys >> 20));
        Line(L"Physical Memory:", Text);
        wsprintfW(Text, L"%lu MB, %lu MB free", (DWORD)(Memory.ullTotalPageFile >> 20), (DWORD)(Memory.ullAvailPageFile >> 20));
        Line(L"Virtual Memory:", Text);
    }
    GetWindowsDirectoryW(a, _countof(a));
    Line(L"System Folder:", a);
    wsprintfW(Text, L"%d x %d", GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    Line(L"Screen:", Text);

    GetAdaptersInfo(NULL, &Size);
    if (Size && (Adapters = malloc(Size)))
    {
        if (GetAdaptersInfo(Adapters, &Size) == ERROR_SUCCESS)
        {
            for (p = Adapters; p; p = p->Next)
            {
                ConPrintf(StdOut, L"%-28ls%hs%ls%hs\n", L"Network Card:", p->Description, *p->Description ? L", " : L"",
                          p->IpAddressList.IpAddress.String);
            }
        }
        free(Adapters);
    }
    return 0;
}
