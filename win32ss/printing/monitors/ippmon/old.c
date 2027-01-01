/*
 * PROJECT:     PawOS IPP Port Monitor
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Printers from before IPP, with the help of Linux's drivers
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * Older printers only understand their maker's own language, and tell their name when they are asked (an ID like
 * "MFG:EPSON;MDL:Stylus C86;CMD:ESCPL2;"). The drivers that Linux has for them are programs of their own here,
 * see win32ss/printing/oldprinters. The one that knows the printer best turns our pages into its language.
 */

#include "precomp.h"
#include <winioctl.h>
#include <setupapi.h>
#include <usbprint.h>
#include <pawusbprint.h>

#define PIECE           16384
#define FIND_TIMEOUT    60000
#define PRINT_TIMEOUT   (15 * 60 * 1000)

/* The status byte that every USB printer has */
#define STATUS_NOT_ERROR    0x08
#define STATUS_PAPER_EMPTY  0x20

/* In this order if two know a printer equally well */
static const PCWSTR apwszDrivers[] = { L"brlaser", L"hpcups", L"splix", L"foo2zjs", L"gutenprint" };

/* THE PROGRAMS **************************************************************/

/** Runs a driver. Both files are read and written from where they are. */
static DWORD
RunDriver(PCWSTR pwszDriver, PCWSTR pwszArguments, HANDLE hIn, HANDLE hOut, DWORD dwTimeout, PCANCELED pfnCanceled, PVOID pContext)
{
    DWORD dwCode = 0, dwError = ERROR_SUCCESS, dwStart = GetTickCount();
    PROCESS_INFORMATION Process;
    STARTUPINFOW Startup;
    WCHAR wszCommand[2048], wszSystem[MAX_PATH];

    GetSystemDirectoryW(wszSystem, _countof(wszSystem));
    StringCchPrintfW(wszCommand, _countof(wszCommand), L"\"%s\\prn_%s.exe\" %s", wszSystem, pwszDriver, pwszArguments);

    ZeroMemory(&Startup, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdInput = hIn;
    Startup.hStdOutput = hOut;
    if (hIn)
        SetHandleInformation(hIn, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    SetHandleInformation(hOut, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    if (!CreateProcessW(NULL, wszCommand, NULL, NULL, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, NULL, wszSystem, &Startup, &Process))
        dwError = GetLastError();
    if (hIn)
        SetHandleInformation(hIn, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hOut, HANDLE_FLAG_INHERIT, 0);
    if (dwError != ERROR_SUCCESS)
    {
        ERR("Starting %S failed with error %lu\n", wszCommand, dwError);
        return dwError;
    }

    while (WaitForSingleObject(Process.hProcess, 250) == WAIT_TIMEOUT)
    {
        if (pfnCanceled && pfnCanceled(pContext))
            dwError = ERROR_CANCELLED;
        else if (GetTickCount() - dwStart > dwTimeout)
            dwError = ERROR_TIMEOUT;
        if (dwError != ERROR_SUCCESS)
        {
            TerminateProcess(Process.hProcess, 1);
            WaitForSingleObject(Process.hProcess, 5000);
            break;
        }
    }

    if (dwError == ERROR_SUCCESS && (!GetExitCodeProcess(Process.hProcess, &dwCode) || dwCode))
    {
        ERR("The printer driver %S ended with %lx\n", pwszDriver, dwCode);
        dwError = ERROR_BAD_DRIVER;
    }
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    return dwError;
}

typedef struct _DRIVER_ANSWER
{
    int iScore;
    WCHAR wszModel[128];
    WCHAR wszFirmware[32];              /* A file that the printer forgets when it's switched off */
    CHAR szText[8192];
} DRIVER_ANSWER, *PDRIVER_ANSWER;

/** What a driver knows about a printer. The score is 0 if it is nothing. */
static DWORD
AskDriver(PCWSTR pwszDriver, PCWSTR pwszId, PDRIVER_ANSWER pAnswer)
{
    DWORD cb = 0, dwError;
    HANDLE hOut = CreateSpoolTemp();
    PSTR psz, pszEnd;
    PWSTR p;
    WCHAR wszArguments[600];

    ZeroMemory(pAnswer, sizeof(*pAnswer));
    if (hOut == INVALID_HANDLE_VALUE)
        return GetLastError();

    StringCchPrintfW(wszArguments, _countof(wszArguments), L"find \"%s", pwszId);
    for (p = wszArguments + 6; *p; p++)
    {
        /* It comes from outside, so nothing in it may end the argument */
        if (*p == L'"' || *p == L'\\' || *p < L' ')
            *p = L' ';
    }
    StringCchCatW(wszArguments, _countof(wszArguments), L"\"");

    dwError = RunDriver(pwszDriver, wszArguments, NULL, hOut, FIND_TIMEOUT, NULL, NULL);
    if (dwError == ERROR_SUCCESS)
    {
        SetFilePointer(hOut, 0, NULL, FILE_BEGIN);
        ReadFile(hOut, pAnswer->szText, sizeof(pAnswer->szText) - 1, &cb, NULL);
        if (!strncmp(pAnswer->szText, "score ", 6))
            pAnswer->iScore = atoi(pAnswer->szText + 6);
        psz = strstr(pAnswer->szText, "\nmodel ");
        if (psz)
        {
            psz += 7;
            pszEnd = psz + strcspn(psz, "\r\n");
            MultiByteToWideChar(CP_UTF8, 0, psz, pszEnd - psz, pAnswer->wszModel, _countof(pAnswer->wszModel) - 1);
        }
        else
        {
            pAnswer->iScore = 0;
        }
        psz = strstr(pAnswer->szText, "\nfirmware ");
        if (psz)
        {
            psz += 10;
            MultiByteToWideChar(CP_UTF8, 0, psz, strcspn(psz, "\r\n/\\"), pAnswer->wszFirmware, _countof(pAnswer->wszFirmware) - 1);
        }
    }
    CloseHandle(hOut);
    return dwError;
}

/** Looks for the driver that fits best and remembers it in the endpoint. */
BOOL
ChooseDriver(PENDPOINT pEndpoint)
{
    int iBest = 0;
    PDRIVER_ANSWER pAnswer = HeapAlloc(GetProcessHeap(), 0, sizeof(*pAnswer));
    ULONG i;

    if (!pAnswer)
        return FALSE;

    for (i = 0; i < _countof(apwszDrivers); i++)
    {
        if (AskDriver(apwszDrivers[i], pEndpoint->wszId, pAnswer) == ERROR_SUCCESS && pAnswer->iScore > iBest)
        {
            iBest = pAnswer->iScore;
            StringCchCopyW(pEndpoint->wszDriver, _countof(pEndpoint->wszDriver), apwszDrivers[i]);
        }
    }

    HeapFree(GetProcessHeap(), 0, pAnswer);
    return iBest != 0;
}

/** What an older printer can do, in the same words as a modern one. */
DWORD
QueryOldPrinter(const ENDPOINT *pEndpoint, PPRINTER_INFO pInfo)
{
    DWORD dwError;
    int iDuplex = 0;
    PDRIVER_ANSWER pAnswer = HeapAlloc(GetProcessHeap(), 0, sizeof(*pAnswer));
    PSTR psz, pszNext;
    PAWPRINT_MEDIA aMedia[64];
    ULONG cMedia = 0;

    ZeroMemory(pInfo, sizeof(*pInfo));
    if (!pAnswer)
        return ERROR_NOT_ENOUGH_MEMORY;

    dwError = AskDriver(pEndpoint->wszDriver, pEndpoint->wszId, pAnswer);
    if (dwError == ERROR_SUCCESS && !pAnswer->iScore)
        dwError = ERROR_NOT_SUPPORTED;

    ZeroMemory(aMedia, sizeof(aMedia));
    for (psz = pAnswer->szText; dwError == ERROR_SUCCESS && *psz; psz = pszNext)
    {
        pszNext = psz + strcspn(psz, "\r\n");
        while (*pszNext == '\r' || *pszNext == '\n')
            *pszNext++ = 0;

        if (!strncmp(psz, "name ", 5))
            MultiByteToWideChar(CP_UTF8, 0, psz + 5, -1, pInfo->wszModel, _countof(pInfo->wszModel) - 1);
        else if (!strncmp(psz, "color ", 6))
            pInfo->bColor = atoi(psz + 6) != 0;
        else if (!strncmp(psz, "duplex ", 7))
            iDuplex = atoi(psz + 7);
        else if (!strncmp(psz, "back ", 5))
            pInfo->Back = (SHEET_BACK)min(max(atoi(psz + 5), BackNormal), BackManualTumble);
        else if (!strncmp(psz, "dpi ", 4))
            pInfo->ulDpi = atoi(psz + 4);
        else if (!strncmp(psz, "media ", 6) && cMedia < _countof(aMedia) &&
                 sscanf(psz + 6, "%lu %lu %lu %lu %lu %lu", &aMedia[cMedia].ulWidth, &aMedia[cMedia].ulHeight,
                        &aMedia[cMedia].ulMarginLeft, &aMedia[cMedia].ulMarginTop,
                        &aMedia[cMedia].ulMarginRight, &aMedia[cMedia].ulMarginBottom) == 6)
        {
            cMedia++;
        }
    }

    if (dwError == ERROR_SUCCESS && (!cMedia || pInfo->ulDpi < 100 || pInfo->ulDpi > 2400))
        dwError = ERROR_BAD_DRIVER;
    if (dwError == ERROR_SUCCESS)
    {
        StringCchCopyW(pInfo->wszName, _countof(pInfo->wszName), pInfo->wszModel);
        pInfo->bPwg = pInfo->bGray = TRUE;
        pInfo->bDuplex = iDuplex != 0;
        dwError = MakeCaps(pInfo, aMedia, cMedia);
    }

    HeapFree(GetProcessHeap(), 0, pAnswer);
    return dwError;
}

/* THE CABLE *****************************************************************/

static BOOL
DeviceQuestion(HANDLE hDevice, DWORD dwCode, PVOID pv, DWORD cb, PDWORD pcbDone)
{
    BOOL bOk;
    OVERLAPPED Overlapped;

    *pcbDone = 0;
    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Overlapped.hEvent)
        return FALSE;
    bOk = DeviceIoControl(hDevice, dwCode, NULL, 0, pv, cb, pcbDone, &Overlapped);
    if (!bOk && GetLastError() == ERROR_IO_PENDING)
        bOk = GetOverlappedResult(hDevice, &Overlapped, pcbDone, TRUE);
    CloseHandle(Overlapped.hEvent);
    return bOk;
}

/** The name a printer on the cable has for itself. Some lasers from HP add to it once they have their firmware: that is
 *  left out, so that it stays the same printer, and told in pbFirmware. */
BOOL
ReadUsbId(HANDLE hDevice, PWSTR pwszId, DWORD cchId, PBOOL pbFirmware)
{
    PWSTR pwsz, pwszEnd;
    BYTE aj[1024];
    DWORD cb, cbSays, i;

    if (!DeviceQuestion(hDevice, IOCTL_USBPRINT_GET_1284_ID, aj, sizeof(aj) - 1, &cb) || cb < 6)
        return FALSE;

    /* The length comes first and counts itself, though some printers forget that or swap its bytes */
    cbSays = (aj[0] << 8) | aj[1];
    if (cbSays >= 6 && cbSays < cb)
        cb = cbSays;
    for (i = 0; i + 2 < cb && i + 1 < cchId && aj[i + 2]; i++)
        pwszId[i] = (aj[i + 2] < ' ' || aj[i + 2] == '"') ? L' ' : aj[i + 2];
    pwszId[i] = 0;

    pwsz = wcsstr(pwszId, L"FWVER:");
    if (pbFirmware)
        *pbFirmware = (pwsz != NULL);
    if (pwsz)
    {
        pwszEnd = wcschr(pwsz, L';');
        pwszEnd = pwszEnd ? pwszEnd + 1 : pwsz + wcslen(pwsz);
        MoveMemory(pwsz, pwszEnd, (wcslen(pwszEnd) + 1) * sizeof(WCHAR));
    }
    return i > 4;
}

/** Finds the printer on the cable again, wherever it is plugged in. */
static HANDLE
OpenOldPrinter(const ENDPOINT *pEndpoint, PBOOL pbFirmware)
{
    BYTE ajDetail[sizeof(DWORD) + MAX_PATH * sizeof(WCHAR) + 8];
    DWORD cb, i;
    HANDLE hDevice, hFound = INVALID_HANDLE_VALUE;
    PAWUSB_INFO Info;
    HDEVINFO hInfo;
    PSP_DEVICE_INTERFACE_DETAIL_DATA_W pDetail = (PVOID)ajDetail;
    SP_DEVICE_INTERFACE_DATA Interface;
    WCHAR wszId[_countof(pEndpoint->wszId)];

    hInfo = SetupDiGetClassDevsW(&GUID_DEVINTERFACE_USBPRINT, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (hInfo == INVALID_HANDLE_VALUE)
        return INVALID_HANDLE_VALUE;

    Interface.cbSize = sizeof(Interface);
    for (i = 0; hFound == INVALID_HANDLE_VALUE &&
                SetupDiEnumDeviceInterfaces(hInfo, NULL, &GUID_DEVINTERFACE_USBPRINT, i, &Interface); i++)
    {
        pDetail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(hInfo, &Interface, pDetail, sizeof(ajDetail), NULL, NULL))
            continue;
        hDevice = CreateFileW(pDetail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        if (hDevice == INVALID_HANDLE_VALUE)
            continue;
        if (ReadUsbId(hDevice, wszId, _countof(wszId), pbFirmware) && !wcscmp(wszId, pEndpoint->wszId) &&
            (!DeviceQuestion(hDevice, IOCTL_PAWUSB_GET_INFO, &Info, sizeof(Info), &cb) || !Info.bHasLanguage ||
             DeviceQuestion(hDevice, IOCTL_PAWUSB_OWN_LANGUAGE, NULL, 0, &cb)))
        {
            hFound = hDevice;
        }
        else
            CloseHandle(hDevice);
    }
    SetupDiDestroyDeviceInfoList(hInfo);
    return hFound;
}

/** Tells the user what the printer waits for. */
static VOID
ShowPrinterStatus(HANDLE hDevice, PJOB pJob)
{
    BYTE bStatus = 0;
    DWORD cb;

    if (!DeviceQuestion(hDevice, IOCTL_USBPRINT_GET_LPT_STATUS, &bStatus, 1, &cb) || cb != 1)
        return;
    if (bStatus & STATUS_PAPER_EMPTY)
        SetStatus(pJob, IDS_PAPER_EMPTY, JOB_STATUS_PAPEROUT);
    else if (!(bStatus & STATUS_NOT_ERROR))
        SetStatus(pJob, IDS_ATTENTION, JOB_STATUS_USER_INTERVENTION);
    else
        SetStatus(pJob, IDS_PRINTING, 0);
}

/** Sends the finished job over the cable. The printer takes it as fast as it can print. */
static DWORD
SendOverCable(HANDLE hDevice, HANDLE hFile, PJOB pJob)
{
    DWORD cbDone, cbNow, dwError = ERROR_SUCCESS, dwWaited;
    OVERLAPPED Overlapped;
    PBYTE pj = HeapAlloc(GetProcessHeap(), 0, PIECE);

    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!pj || !Overlapped.hEvent)
        dwError = ERROR_NOT_ENOUGH_MEMORY;

    SetFilePointer(hFile, 0, NULL, FILE_BEGIN);
    while (dwError == ERROR_SUCCESS && ReadFile(hFile, pj, PIECE, &cbNow, NULL) && cbNow)
    {
        ResetEvent(Overlapped.hEvent);
        if (!WriteFile(hDevice, pj, cbNow, &cbDone, &Overlapped) && GetLastError() != ERROR_IO_PENDING)
        {
            dwError = GetLastError();
            break;
        }
        for (dwWaited = 0; WaitForSingleObject(Overlapped.hEvent, 500) == WAIT_TIMEOUT; dwWaited += 500)
        {
            if (JobCanceled(pJob))
            {
                CancelIo(hDevice);
                dwError = ERROR_CANCELLED;
                break;
            }
            if (dwWaited && !(dwWaited % 3000))
                ShowPrinterStatus(hDevice, pJob);
        }
        if (!GetOverlappedResult(hDevice, &Overlapped, &cbDone, TRUE) && dwError == ERROR_SUCCESS)
            dwError = GetLastError();
        else if (cbDone != cbNow && dwError == ERROR_SUCCESS)
            dwError = ERROR_WRITE_FAULT;
        if (dwWaited >= 3000)
            SetStatus(pJob, IDS_PRINTING, 0);
        if (JobCanceled(pJob))
            dwError = ERROR_CANCELLED;
    }

    if (dwError == ERROR_CANCELLED)
        DeviceQuestion(hDevice, IOCTL_USBPRINT_SOFT_RESET, NULL, 0, &cbDone);
    if (Overlapped.hEvent)
        CloseHandle(Overlapped.hEvent);
    if (pj)
        HeapFree(GetProcessHeap(), 0, pj);
    return dwError;
}

/* PRINTING ******************************************************************/

/** Turns the document into the printer's language. Documents that already are in it stay as they are. */
static DWORD
MakePrinterLanguage(const ENDPOINT *pEndpoint, HANDLE hFile, PJOB pJob, PHANDLE phResult, PULONG pcCopies,
                    PBOOL pbNeedsFirmware, PHANDLE phFirmware)
{
    BYTE aj[4];
    DWORD cb = 0, dwError;
    HANDLE hOut, hPages;
    PDRIVER_ANSWER pAnswer;
    PRINTER_INFO Info;
    RASTER_JOB Raster;
    WCHAR wszArguments[200], wszFile[MAX_PATH];

    *phResult = *phFirmware = INVALID_HANDLE_VALUE;
    *pcCopies = 1;

    SetFilePointer(hFile, 0, NULL, FILE_BEGIN);
    ReadFile(hFile, aj, sizeof(aj), &cb, NULL);
    if (cb != 4 || memcmp(aj, "RaS2", 4))
        return ERROR_SUCCESS;

    dwError = QueryOldPrinter(pEndpoint, &Info);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    if (!DetectFormat(hFile, &Info, &Raster) || !Raster.ulWidth)
        dwError = ERROR_INVALID_DATATYPE;
    if (dwError == ERROR_SUCCESS)
        dwError = ConvertRaster(hFile, &Info, &hPages);
    FreePrinterInfo(&Info);
    if (dwError != ERROR_SUCCESS)
        return dwError;
    *pcCopies = max(Raster.cCopies, 1);

    hOut = CreateSpoolTemp();
    pAnswer = HeapAlloc(GetProcessHeap(), 0, sizeof(*pAnswer));
    if (hOut == INVALID_HANDLE_VALUE)
        dwError = GetLastError();
    else if (!pAnswer)
        dwError = ERROR_NOT_ENOUGH_MEMORY;
    else
        dwError = AskDriver(pEndpoint->wszDriver, pEndpoint->wszId, pAnswer);

    if (dwError == ERROR_SUCCESS && pAnswer->wszFirmware[0])
    {
        /* Not ours to give away, so the user has to have it from the maker */
        cb = sizeof(wszFile);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Print", L"FirmwareFolder",
                         RRF_RT_REG_SZ, NULL, wszFile, &cb) != ERROR_SUCCESS)
        {
            GetSystemDirectoryW(wszFile, _countof(wszFile));
            StringCchCatW(wszFile, _countof(wszFile), L"\\spool\\firmware");
        }
        StringCchCatW(wszFile, _countof(wszFile), L"\\");
        StringCchCatW(wszFile, _countof(wszFile), pAnswer->wszFirmware);
        *phFirmware = CreateFileW(wszFile, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (*phFirmware == INVALID_HANDLE_VALUE)
            WARN("%S isn't there, the printer may stay silent\n", wszFile);
        *pbNeedsFirmware = TRUE;
    }

    if (dwError == ERROR_SUCCESS)
    {
        StringCchPrintfW(wszArguments, _countof(wszArguments), L"print \"%s\" - -", pAnswer->wszModel);
        SetFilePointer(hPages, 0, NULL, FILE_BEGIN);
        dwError = RunDriver(pEndpoint->wszDriver, wszArguments, hPages, hOut, PRINT_TIMEOUT, JobCanceled, pJob);
    }

    CloseHandle(hPages);
    if (pAnswer)
        HeapFree(GetProcessHeap(), 0, pAnswer);
    if (dwError == ERROR_SUCCESS)
        *phResult = hOut;
    else if (hOut != INVALID_HANDLE_VALUE)
        CloseHandle(hOut);
    return dwError;
}

DWORD
PrintOldFile(const ENDPOINT *pEndpoint, HANDLE hFile, PJOB pJob)
{
    DWORD dwError;
    BOOL bHasFirmware, bNeedsFirmware = FALSE;
    HANDLE hDevice, hFirmware, hResult;
    ULONG cCopies, cWaits = 0, i;

    SetStatus(pJob, IDS_SENDING, 0);
    dwError = MakePrinterLanguage(pEndpoint, hFile, pJob, &hResult, &cCopies, &bNeedsFirmware, &hFirmware);
    if (dwError != ERROR_SUCCESS)
    {
        if (hFirmware != INVALID_HANDLE_VALUE)
            CloseHandle(hFirmware);
        if (dwError != ERROR_CANCELLED)
            SetStatus(pJob, IDS_WRONG_FORMAT, JOB_STATUS_ERROR);
        return dwError;
    }

    for (i = 0; i < cCopies; )
    {
        hDevice = OpenOldPrinter(pEndpoint, &bHasFirmware);
        if (hDevice == INVALID_HANDLE_VALUE)
        {
            SetStatus(pJob, IDS_OFFLINE, JOB_STATUS_OFFLINE);
            if (!WaitJob(pJob, 3000))
            {
                dwError = ERROR_CANCELLED;
                break;
            }
            continue;
        }

        if (bNeedsFirmware && !bHasFirmware)
        {
            if (hFirmware == INVALID_HANDLE_VALUE)
            {
                CloseHandle(hDevice);
                SetStatus(pJob, IDS_FIRMWARE, JOB_STATUS_ERROR);
                dwError = ERROR_FILE_NOT_FOUND;
                break;
            }

            /* It starts anew with it, which takes some seconds. Whoever doesn't tell afterwards gets the pages anyway */
            if (!cWaits++)
            {
                dwError = SendOverCable(hDevice, hFirmware, pJob);
                if (dwError != ERROR_SUCCESS && dwError != ERROR_CANCELLED)
                    cWaits = 0;
            }
            if (cWaits < 6)
            {
                CloseHandle(hDevice);
                if (dwError == ERROR_CANCELLED || !WaitJob(pJob, 3000))
                {
                    dwError = ERROR_CANCELLED;
                    break;
                }
                continue;
            }
        }

        SetStatus(pJob, IDS_PRINTING, 0);
        dwError = SendOverCable(hDevice, hResult != INVALID_HANDLE_VALUE ? hResult : hFile, pJob);
        CloseHandle(hDevice);
        if (dwError == ERROR_SUCCESS)
        {
            i++;
            continue;
        }
        if (dwError == ERROR_CANCELLED)
            break;

        /* Switched off or pulled out in the middle: this copy starts again when it's back */
        cWaits = 0;
        WARN("Sending to the printer broke off, error %lu\n", dwError);
        SetStatus(pJob, IDS_OFFLINE, JOB_STATUS_OFFLINE);
        if (!WaitJob(pJob, 3000))
        {
            dwError = ERROR_CANCELLED;
            break;
        }
    }

    if (hFirmware != INVALID_HANDLE_VALUE)
        CloseHandle(hFirmware);
    if (hResult != INVALID_HANDLE_VALUE)
        CloseHandle(hResult);
    return dwError;
}
