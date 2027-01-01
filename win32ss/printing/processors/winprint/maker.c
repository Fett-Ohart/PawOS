/*
 * PROJECT:     ReactOS Standard Print Processor
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Printing with the driver of the printer's maker
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * Programs always hand over finished pages (PWG Raster). makerprn.exe loads the maker's driver and has it turn them
 * into what the printer wants to hear.
 */

#include "precomp.h"
#include <strsafe.h>
#include <pawprint.h>

/* A driver that says nothing for this long hangs */
#define SILENCE_LIMIT   (10 * 60 * 1000)

/** "Printer, Job N" without the job. */
static void
CopyPrinterName(PWSTR pwszPrinter, DWORD cchPrinter, PCWSTR pwszPrinterAndJob)
{
    PWSTR p;

    StringCchCopyW(pwszPrinter, cchPrinter, pwszPrinterAndJob);
    p = wcsrchr(pwszPrinter, L',');
    if (p)
        *p = 0;
}

/** Tells whether somebody installed a driver other than PawOS's own for this printer. */
BOOL
HasMakerDriver(PCWSTR pwszPrinterAndJob)
{
    BOOL bResult = FALSE;
    DWORD cb = 0;
    HANDLE hPrinter;
    HKEY hKey;
    PPRINTER_INFO_2W pInfo;
    WCHAR wszPrinter[MAX_PATH + 32], wszKey[512], wszFile[MAX_PATH];

    CopyPrinterName(wszPrinter, _countof(wszPrinter), pwszPrinterAndJob);
    if (!OpenPrinterW(wszPrinter, &hPrinter, NULL))
        return FALSE;

    GetPrinterW(hPrinter, 2, NULL, 0, &cb);
    pInfo = cb ? DllAllocSplMem(cb) : NULL;
    if (!pInfo)
    {
        ClosePrinter(hPrinter);
        return FALSE;
    }

    if (GetPrinterW(hPrinter, 2, (PBYTE)pInfo, cb, &cb) && pInfo->pDriverName &&
        _wcsicmp(pInfo->pDriverName, PAWPRINT_DRIVER_NAME) &&
        SUCCEEDED(StringCchPrintfW(wszKey, _countof(wszKey), L"SYSTEM\\CurrentControlSet\\Control\\Print\\Environments\\"
                                   L"Windows x64\\Drivers\\Version-3\\%s", pInfo->pDriverName)) &&
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, wszKey, 0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        cb = sizeof(wszFile);
        bResult = RegQueryValueExW(hKey, L"Driver", NULL, NULL, (PBYTE)wszFile, &cb) == ERROR_SUCCESS && *wszFile;
        RegCloseKey(hKey);
    }

    DllFreeSplMem(pInfo);
    ClosePrinter(hPrinter);
    return bResult;
}

DWORD
PrintWithMakerDriver(PWINPRINT_HANDLE pHandle, PCWSTR pwszPrinterAndJob, HANDLE hPrintMonitor)
{
    BYTE ajBuffer[16384];
    DWORD cb, cbWritten, dwCode = 1, dwError = ERROR_SUCCESS, dwLast;
    HANDLE hRead = NULL, hWrite = NULL, hNull;
    PROCESS_INFORMATION Process;
    SECURITY_ATTRIBUTES Security = { sizeof(Security), NULL, TRUE };
    STARTUPINFOW Startup;
    PWSTR p;
    WCHAR wszPrinter[MAX_PATH + 32], wszName[64], wszSystem[MAX_PATH], wszCommand[1024];

    CopyPrinterName(wszPrinter, _countof(wszPrinter), pwszPrinterAndJob);

    // The name only shows up on some printers' displays. It can't be allowed to end the quotes
    StringCchCopyW(wszName, _countof(wszName), pHandle->pwszDocumentName ? pHandle->pwszDocumentName : L"Document");
    for (p = wszName; *p; p++)
        if (*p == L'"' || *p == L'\\') *p = L' ';

    GetSystemDirectoryW(wszSystem, _countof(wszSystem));
    if (FAILED(StringCchPrintfW(wszCommand, _countof(wszCommand), L"\"%s\\makerprn.exe\" print \"%s\" job: %lu \"%s\"",
                                wszSystem, wszPrinter, pHandle->dwJobID, wszName)))
        return ERROR_INVALID_PARAMETER;

    if (!CreatePipe(&hRead, &hWrite, &Security, 65536))
        return GetLastError();
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    hNull = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &Security,
                        OPEN_EXISTING, 0, NULL);

    ZeroMemory(&Startup, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdInput = hNull;
    Startup.hStdOutput = hWrite;
    Startup.hStdError = hNull;
    if (!CreateProcessW(NULL, wszCommand, NULL, NULL, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, NULL,
                        wszSystem, &Startup, &Process))
        dwError = GetLastError();
    CloseHandle(hWrite);
    if (hNull != INVALID_HANDLE_VALUE)
        CloseHandle(hNull);
    if (dwError != ERROR_SUCCESS)
    {
        ERR("Starting makerprn.exe failed with error %lu!\n", dwError);
        CloseHandle(hRead);
        return dwError;
    }

    for (dwLast = GetTickCount(); ; )
    {
        // Fails when the program has ended and everything is read
        if (!PeekNamedPipe(hRead, NULL, 0, NULL, &cb, NULL))
            break;
        if (!cb)
        {
            if (GetTickCount() - dwLast > SILENCE_LIMIT)
            {
                dwError = ERROR_TIMEOUT;
                break;
            }
            Sleep(20);
            continue;
        }
        if (!ReadFile(hRead, ajBuffer, sizeof(ajBuffer), &cb, NULL) || !cb)
            break;
        if (!WritePrinter(hPrintMonitor, ajBuffer, cb, &cbWritten))
        {
            // Most likely the user cancelled the job
            dwError = GetLastError();
            break;
        }
        dwLast = GetTickCount();
    }

    if (dwError != ERROR_SUCCESS || WaitForSingleObject(Process.hProcess, 30000) == WAIT_TIMEOUT)
        TerminateProcess(Process.hProcess, 1);
    WaitForSingleObject(Process.hProcess, 5000);
    if (dwError == ERROR_SUCCESS && (!GetExitCodeProcess(Process.hProcess, &dwCode) || dwCode))
    {
        ERR("The maker's driver for \"%S\" ended with %lx!\n", wszPrinter, dwCode);
        dwError = ERROR_BAD_DRIVER;
    }

    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    CloseHandle(hRead);
    return dwError;
}
