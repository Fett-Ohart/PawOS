/*
 * PROJECT:     PawOS Local Spooler
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Adding, changing and removing printers, and keeping the lists consistent
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#include "precomp.h"
#include <strsafe.h>
#include <pawprint.h>

/* Guards all lists of the Local Spooler. Never held while a port is doing its work. */
CRITICAL_SECTION SpoolerLock;

static const WCHAR wszUserPath[] = L"Software\\Microsoft\\Windows NT\\CurrentVersion\\";

/* REGISTRY HELPERS **********************************************************/

static LONG
_SetString(HKEY hKey, PCWSTR pwszName, PCWSTR pwszValue)
{
    if (!pwszValue)
        pwszValue = L"";

    return RegSetValueExW(hKey, pwszName, 0, REG_SZ, (const BYTE*)pwszValue, (wcslen(pwszValue) + 1) * sizeof(WCHAR));
}

static LONG
_SetDword(HKEY hKey, PCWSTR pwszName, DWORD dwValue)
{
    return RegSetValueExW(hKey, pwszName, 0, REG_DWORD, (const BYTE*)&dwValue, sizeof(dwValue));
}

/** Copies all values and subkeys. Needed for renaming, as a key itself can't be renamed. */
static LONG
_CopyKey(HKEY hFrom, HKEY hTo)
{
    DWORD cbData, cchName, dwType, i;
    HKEY hSubFrom, hSubTo;
    LONG lResult;
    PBYTE pData;
    WCHAR wszName[256];

    for (i = 0; ; i++)
    {
        cchName = _countof(wszName);
        cbData = 0;
        lResult = RegEnumValueW(hFrom, i, wszName, &cchName, NULL, &dwType, NULL, &cbData);
        if (lResult == ERROR_NO_MORE_ITEMS)
            break;
        if (lResult != ERROR_SUCCESS)
            return lResult;

        pData = DllAllocSplMem(cbData + 1);
        if (!pData)
            return ERROR_NOT_ENOUGH_MEMORY;

        lResult = RegQueryValueExW(hFrom, wszName, NULL, &dwType, pData, &cbData);
        if (lResult == ERROR_SUCCESS)
            lResult = RegSetValueExW(hTo, wszName, 0, dwType, pData, cbData);

        DllFreeSplMem(pData);
        if (lResult != ERROR_SUCCESS)
            return lResult;
    }

    for (i = 0; ; i++)
    {
        cchName = _countof(wszName);
        lResult = RegEnumKeyExW(hFrom, i, wszName, &cchName, NULL, NULL, NULL, NULL);
        if (lResult == ERROR_NO_MORE_ITEMS)
            return ERROR_SUCCESS;
        if (lResult != ERROR_SUCCESS)
            return lResult;

        lResult = RegOpenKeyExW(hFrom, wszName, 0, KEY_READ, &hSubFrom);
        if (lResult != ERROR_SUCCESS)
            return lResult;

        lResult = RegCreateKeyExW(hTo, wszName, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hSubTo, NULL);
        if (lResult == ERROR_SUCCESS)
        {
            lResult = _CopyKey(hSubFrom, hSubTo);
            RegCloseKey(hSubTo);
        }

        RegCloseKey(hSubFrom);
        if (lResult != ERROR_SUCCESS)
            return lResult;
    }
}

/* PER-USER PRINTER LISTS ****************************************************/

/**
 * Programs look up printers in three places below HKEY_CURRENT_USER, which used to be sections of win.ini:
 * "Devices", "PrinterPorts" and the "Device" value (the default printer) of "Windows".
 * Bring them in line with our list. Expects the lock to be held.
 */
static BOOL
_SyncUserKey(HKEY hUser)
{
    static const PCWSTR apwszSections[] = { L"Devices", L"PrinterPorts" };

    BOOL bChanged = FALSE;
    DWORD cbData, cchName, dwType, i, s;
    HKEY hKey;
    LONG lResult;
    PLOCAL_PRINTER pPrinter;
    PSKIPLIST_NODE pNode;
    PWSTR p, pwszName;
    WCHAR wszName[MAX_PRINTER_NAME + 1];
    WCHAR wszOld[MAX_PRINTER_NAME + MAX_PATH + 32];
    WCHAR wszPath[MAX_PATH];
    WCHAR wszValue[MAX_PRINTER_NAME + MAX_PATH + 32];

    for (s = 0; s < _countof(apwszSections); s++)
    {
        StringCchPrintfW(wszPath, _countof(wszPath), L"%s%s", wszUserPath, apwszSections[s]);
        if (RegCreateKeyExW(hUser, wszPath, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &hKey, NULL) != ERROR_SUCCESS)
            return FALSE;

        // Remove printers that are gone.
        for (i = 0; ; )
        {
            cchName = _countof(wszName);
            lResult = RegEnumValueW(hKey, i, wszName, &cchName, NULL, NULL, NULL, NULL);
            if (lResult == ERROR_MORE_DATA)
            {
                i++;
                continue;
            }
            if (lResult != ERROR_SUCCESS)
                break;

            // Leave connections to other computers alone.
            pwszName = wszName;
            if (cchName && wszName[0] != L'\\' && !LookupElementSkiplist(&PrinterList, &pwszName, NULL) &&
                RegDeleteValueW(hKey, wszName) == ERROR_SUCCESS)
            {
                bChanged = TRUE;
                continue;
            }
            i++;
        }

        // Add the ones we have.
        for (pNode = PrinterList.Head.Next[0]; pNode; pNode = pNode->Next[0])
        {
            pPrinter = pNode->Element;
            StringCchPrintfW(wszValue, _countof(wszValue), s ? L"winspool,%s,15,45" : L"winspool,%s", pPrinter->pPort->pwszName);

            cbData = sizeof(wszOld) - sizeof(WCHAR);
            ZeroMemory(wszOld, sizeof(wszOld));
            if (RegQueryValueExW(hKey, pPrinter->pwszPrinterName, NULL, &dwType, (PBYTE)wszOld, &cbData) != ERROR_SUCCESS ||
                wcscmp(wszOld, wszValue) != 0)
            {
                _SetString(hKey, pPrinter->pwszPrinterName, wszValue);
                bChanged = TRUE;
            }
        }

        RegCloseKey(hKey);
    }

    // Somebody who has no default printer, or whose default printer is gone, gets the first one we have.
    StringCchPrintfW(wszPath, _countof(wszPath), L"%sWindows", wszUserPath);
    if (RegCreateKeyExW(hUser, wszPath, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return bChanged;

    cbData = sizeof(wszOld) - sizeof(WCHAR);
    ZeroMemory(wszOld, sizeof(wszOld));
    if (RegQueryValueExW(hKey, L"Device", NULL, &dwType, (PBYTE)wszOld, &cbData) != ERROR_SUCCESS)
        wszOld[0] = 0;

    pPrinter = NULL;
    p = wcsstr(wszOld, L",winspool,");
    if (p)
    {
        *p = 0;
        pwszName = wszOld;
        pPrinter = LookupElementSkiplist(&PrinterList, &pwszName, NULL);
    }

    if (!pPrinter && wszOld[0] != L'\\')
    {
        pNode = PrinterList.Head.Next[0];
        if (pNode)
        {
            pPrinter = pNode->Element;
            StringCchPrintfW(wszValue, _countof(wszValue), L"%s,winspool,%s", pPrinter->pwszPrinterName, pPrinter->pPort->pwszName);
            _SetString(hKey, L"Device", wszValue);
            bChanged = TRUE;
        }
        else if (wszOld[0])
        {
            _SetString(hKey, L"Device", L"");
            bChanged = TRUE;
        }
    }

    RegCloseKey(hKey);
    return bChanged;
}

/** Updates the lists of everybody who is logged on. */
static void
_SyncAllUsers(void)
{
    DWORD cchName, i;
    HANDLE hToken = NULL;
    HKEY hUser;
    WCHAR wszName[256];

    // We may be impersonating somebody who isn't allowed to do this.
    if (OpenThreadToken(GetCurrentThread(), TOKEN_IMPERSONATE, TRUE, &hToken))
        RevertToSelf();

    for (i = 0; ; i++)
    {
        cchName = _countof(wszName);
        if (RegEnumKeyExW(HKEY_USERS, i, wszName, &cchName, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;

        if (cchName > 8 && _wcsicmp(&wszName[cchName - 8], L"_Classes") == 0)
            continue;

        if (RegOpenKeyExW(HKEY_USERS, wszName, 0, KEY_READ | KEY_WRITE, &hUser) == ERROR_SUCCESS)
        {
            _SyncUserKey(hUser);
            RegCloseKey(hUser);
        }
    }

    if (hToken)
    {
        SetThreadToken(NULL, hToken);
        CloseHandle(hToken);
    }
}

/** Updates the lists of the user who is calling us: they may have logged on after a printer was found. */
void
SyncCurrentUser(void)
{
    HANDLE hToken;
    HKEY hUser;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &hToken))
        return;

    CloseHandle(hToken);
    if (RegOpenCurrentUser(KEY_READ | KEY_WRITE, &hUser) != ERROR_SUCCESS)
        return;

    _SyncUserKey(hUser);
    RegCloseKey(hUser);
}

/* PRINTER LIFETIME **********************************************************/

static void
_FreePrinter(PLOCAL_PRINTER pPrinter)
{
    DllFreeSplMem(pPrinter->pDefaultDevMode);
    DllFreeSplStr(pPrinter->pwszDefaultDatatype);
    DllFreeSplStr(pPrinter->pwszDescription);
    DllFreeSplStr(pPrinter->pwszLocation);
    DllFreeSplStr(pPrinter->pwszPrinterDriver);
    DllFreeSplStr(pPrinter->pwszPrinterName);
    DllFreeSplMem(pPrinter);
}

void
ReferencePrinter(PLOCAL_PRINTER pPrinter)
{
    ++pPrinter->cReferences;
}

void
DereferencePrinter(PLOCAL_PRINTER pPrinter)
{
    if (--pPrinter->cReferences == 0 && pPrinter->bDeleted)
        _FreePrinter(pPrinter);
}

static void
_WriteDevMode(HKEY hKey, PDEVMODEW pDevMode)
{
    RegSetValueExW(hKey, L"Default DevMode", 0, REG_BINARY, (const BYTE*)pDevMode, pDevMode->dmSize + pDevMode->dmDriverExtra);
}

/** Checks whether the name can be a registry key and can be told apart from the other things OpenPrinter opens. */
static BOOL
_IsValidPrinterName(PCWSTR pwszName)
{
    return pwszName && *pwszName && wcslen(pwszName) <= MAX_PRINTER_NAME && !wcspbrk(pwszName, L"\\,!");
}

/** Has the maker's driver tell what the printer can do: papers, edges, color. PawOS's own driver learned that from
 *  the printer already. Nobody waits for it, the answer lands in the settings of the printer. */
static void
AskMakerDriver(PCWSTR pwszPrinter, PCWSTR pwszDriver)
{
    PROCESS_INFORMATION Process;
    STARTUPINFOW Startup;
    WCHAR wszSystem[MAX_PATH], wszCommand[MAX_PATH * 2 + 64];

    if (!_wcsicmp(pwszDriver, PAWPRINT_DRIVER_NAME))
        return;

    GetSystemDirectoryW(wszSystem, _countof(wszSystem));
    StringCchPrintfW(wszCommand, _countof(wszCommand), L"\"%s\\makerprn.exe\" caps \"%s\"", wszSystem, pwszPrinter);
    ZeroMemory(&Startup, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    if (!CreateProcessW(NULL, wszCommand, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, wszSystem, &Startup, &Process))
    {
        ERR("Starting makerprn.exe failed with error %lu!\n", GetLastError());
        return;
    }
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
}

HANDLE WINAPI
LocalAddPrinter(PWSTR pName, DWORD Level, PBYTE pPrinter)
{
    DEVMODEW dmDefault;
    DWORD dwDisposition;
    DWORD dwErrorCode;
    HANDLE hPrinter = NULL;
    HKEY hKey = NULL;
    PCWSTR pwszDatatype;
    PDEVMODEW pDevMode;
    PLOCAL_PRINT_PROCESSOR pPrintProcessor;
    PLOCAL_PRINTER pNewPrinter;
    PPRINTER_INFO_2W pi2 = (PPRINTER_INFO_2W)pPrinter;

    TRACE("LocalAddPrinter(%S, %lu, %p)\n", pName, Level, pPrinter);

    if (Level != 2)
    {
        SetLastError(ERROR_INVALID_LEVEL);
        return NULL;
    }

    if (copy_servername_from_name(pName, NULL))
    {
        // Not for this computer.
        SetLastError(ERROR_INVALID_NAME);
        return NULL;
    }

    if (!pi2)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }

    if (!_IsValidPrinterName(pi2->pPrinterName))
    {
        SetLastError(ERROR_INVALID_PRINTER_NAME);
        return NULL;
    }

    EnterCriticalSection(&SpoolerLock);

    if (LookupElementSkiplist(&PrinterList, &pi2->pPrinterName, NULL))
    {
        dwErrorCode = ERROR_PRINTER_ALREADY_EXISTS;
        goto Cleanup;
    }

    if (!pi2->pPortName || !FindPort(pi2->pPortName))
    {
        dwErrorCode = ERROR_UNKNOWN_PORT;
        goto Cleanup;
    }

    if (!pi2->pDriverName || !*pi2->pDriverName)
    {
        dwErrorCode = ERROR_UNKNOWN_PRINTER_DRIVER;
        goto Cleanup;
    }

    pPrintProcessor = FindPrintProcessor((pi2->pPrintProcessor && *pi2->pPrintProcessor) ? pi2->pPrintProcessor : L"winprint");
    // Makers bring their own print processors, which want to hear Windows' drawing commands.
    // Ours hands finished pages to the maker's driver, so nobody else is needed.
    if (!pPrintProcessor)
        pPrintProcessor = FindPrintProcessor(L"winprint");
    if (!pPrintProcessor)
    {
        dwErrorCode = ERROR_UNKNOWN_PRINTPROCESSOR;
        goto Cleanup;
    }

    pwszDatatype = (pi2->pDatatype && *pi2->pDatatype) ? pi2->pDatatype : L"RAW";
    if (!FindDatatype(pPrintProcessor, (PWSTR)pwszDatatype))
        pwszDatatype = L"RAW";

    pDevMode = pi2->pDevMode;
    if (!pDevMode)
    {
        // A sheet of plain paper with nothing special about it.
        ZeroMemory(&dmDefault, sizeof(dmDefault));
        StringCchCopyW(dmDefault.dmDeviceName, _countof(dmDefault.dmDeviceName), pi2->pPrinterName);
        dmDefault.dmSpecVersion = DM_SPECVERSION;
        dmDefault.dmSize = sizeof(dmDefault);
        dmDefault.dmFields = DM_ORIENTATION | DM_PAPERSIZE | DM_COPIES;
        dmDefault.dmOrientation = DMORIENT_PORTRAIT;
        dmDefault.dmPaperSize = DMPAPER_LETTER;
        dmDefault.dmCopies = 1;
        pDevMode = &dmDefault;
    }

    // Put it all into the registry and read it back in the same way as on the next startup.
    dwErrorCode = (DWORD)RegCreateKeyExW(hPrintersKey, pi2->pPrinterName, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hKey, &dwDisposition);
    if (dwErrorCode != ERROR_SUCCESS)
    {
        ERR("RegCreateKeyExW failed for \"%S\" with status %lu!\n", pi2->pPrinterName, dwErrorCode);
        goto Cleanup;
    }

    _SetString(hKey, L"Name", pi2->pPrinterName);
    _SetString(hKey, L"Share Name", pi2->pShareName);
    _SetString(hKey, L"Port", pi2->pPortName);
    _SetString(hKey, L"Printer Driver", pi2->pDriverName);
    _SetString(hKey, L"Description", pi2->pComment);
    _SetString(hKey, L"Location", pi2->pLocation);
    _SetString(hKey, L"Separator File", pi2->pSepFile);
    _SetString(hKey, L"Print Processor", pPrintProcessor->pwszName);
    _SetString(hKey, L"Datatype", pwszDatatype);
    _SetString(hKey, L"Parameters", pi2->pParameters);
    _SetDword(hKey, L"Attributes", pi2->Attributes | PRINTER_ATTRIBUTE_LOCAL);
    _SetDword(hKey, L"Priority", pi2->Priority ? pi2->Priority : DEF_PRIORITY);
    _SetDword(hKey, L"Default Priority", pi2->DefaultPriority);
    _SetDword(hKey, L"StartTime", pi2->StartTime);
    _SetDword(hKey, L"UntilTime", pi2->UntilTime);
    _SetDword(hKey, L"Status", 0);
    _WriteDevMode(hKey, pDevMode);
    RegCloseKey(hKey);

    dwErrorCode = LoadPrinterFromRegistry(pi2->pPrinterName, &pNewPrinter);
    if (dwErrorCode != ERROR_SUCCESS)
    {
        if (dwDisposition == REG_CREATED_NEW_KEY)
            RegDeleteTreeW(hPrintersKey, pi2->pPrinterName);

        goto Cleanup;
    }

    _SyncAllUsers();

    if (!LocalOpenPrinter(pi2->pPrinterName, &hPrinter, NULL))
        dwErrorCode = GetLastError();

Cleanup:
    LeaveCriticalSection(&SpoolerLock);

    if (dwErrorCode == ERROR_SUCCESS)
    {
        PostMessageW(HWND_BROADCAST, WM_DEVMODECHANGE, 0, 0);
        AskMakerDriver(pi2->pPrinterName, pi2->pDriverName);
    }

    SetLastError(dwErrorCode);
    return hPrinter;
}

HANDLE WINAPI
LocalAddPrinterEx(PWSTR pName, DWORD Level, PBYTE pPrinter, PBYTE pClientInfo, DWORD ClientInfoLevel)
{
    return LocalAddPrinter(pName, Level, pPrinter);
}

static PLOCAL_PRINTER_HANDLE
_GetPrinterHandle(HANDLE hPrinter)
{
    PLOCAL_HANDLE pHandle = (PLOCAL_HANDLE)hPrinter;

    if (!pHandle || pHandle->HandleType != HandleType_Printer)
        return NULL;

    return pHandle->pSpecificHandle;
}

/** Removes a waiting job at once, or asks the printing thread to stop as soon as it can. */
void
CancelJob(PLOCAL_JOB pJob)
{
    DWORD dwJobID = pJob->dwJobID;
    WCHAR wszFullPath[MAX_PATH];

    if (pJob->bThread)
    {
        pJob->dwStatus |= JOB_STATUS_DELETING;
        return;
    }

    FreeJob(pJob);
    GetJobFilePath(L"SPL", dwJobID, wszFullPath);
    DeleteFileW(wszFullPath);
}

static void
_CancelAllJobs(PLOCAL_PRINTER pPrinter)
{
    PSKIPLIST_NODE pNode, pNext;

    for (pNode = pPrinter->JobList.Head.Next[0]; pNode; pNode = pNext)
    {
        pNext = pNode->Next[0];
        CancelJob(pNode->Element);
    }
}

BOOL WINAPI
LocalDeletePrinter(HANDLE hPrinter)
{
    PLOCAL_PRINTER pPrinter;
    PLOCAL_PRINTER_HANDLE pHandle = _GetPrinterHandle(hPrinter);

    TRACE("LocalDeletePrinter(%p)\n", hPrinter);

    if (!pHandle)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    EnterCriticalSection(&SpoolerLock);

    pPrinter = pHandle->pPrinter;
    if (!pPrinter->bDeleted)
    {
        // This frees nothing yet, because the caller still holds a handle.
        ReferencePrinter(pPrinter);
        _CancelAllJobs(pPrinter);
        DeleteElementSkiplist(&PrinterList, pPrinter);
        pPrinter->bDeleted = TRUE;
        pPrinter->dwStatus |= PRINTER_STATUS_PENDING_DELETION;
        RegDeleteTreeW(hPrintersKey, pPrinter->pwszPrinterName);
        _SyncAllUsers();
        DereferencePrinter(pPrinter);
    }

    LeaveCriticalSection(&SpoolerLock);

    PostMessageW(HWND_BROADCAST, WM_DEVMODECHANGE, 0, 0);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

static BOOL
_ReplaceString(HKEY hKey, PCWSTR pwszValueName, PWSTR* ppwszString, PCWSTR pwszNew)
{
    PWSTR pwszCopy;

    if (!pwszNew)
        return TRUE;

    pwszCopy = AllocSplStr(pwszNew);
    if (!pwszCopy)
        return FALSE;

    DllFreeSplStr(*ppwszString);
    *ppwszString = pwszCopy;
    _SetString(hKey, pwszValueName, pwszNew);
    return TRUE;
}

static DWORD
_RenamePrinter(PLOCAL_PRINTER pPrinter, PCWSTR pwszNew, HKEY* phKey)
{
    BOOL bOnlyCase;
    HKEY hNew;
    LONG lResult;
    PWSTR pwszCopy;

    if (!_IsValidPrinterName(pwszNew))
        return ERROR_INVALID_PRINTER_NAME;

    bOnlyCase = (_wcsicmp(pwszNew, pPrinter->pwszPrinterName) == 0);
    if (!bOnlyCase && LookupElementSkiplist(&PrinterList, &pwszNew, NULL))
        return ERROR_PRINTER_ALREADY_EXISTS;

    pwszCopy = AllocSplStr(pwszNew);
    if (!pwszCopy)
        return ERROR_NOT_ENOUGH_MEMORY;

    if (!bOnlyCase)
    {
        lResult = RegCreateKeyExW(hPrintersKey, pwszNew, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hNew, NULL);
        if (lResult == ERROR_SUCCESS)
        {
            lResult = _CopyKey(*phKey, hNew);
            if (lResult != ERROR_SUCCESS)
            {
                RegCloseKey(hNew);
                RegDeleteTreeW(hPrintersKey, pwszNew);
            }
        }

        if (lResult != ERROR_SUCCESS)
        {
            DllFreeSplStr(pwszCopy);
            return lResult;
        }

        RegCloseKey(*phKey);
        *phKey = hNew;
        RegDeleteTreeW(hPrintersKey, pPrinter->pwszPrinterName);
        _SetString(hNew, L"Name", pwszNew);
    }

    // The list is sorted by name.
    DeleteElementSkiplist(&PrinterList, pPrinter);
    DllFreeSplStr(pPrinter->pwszPrinterName);
    pPrinter->pwszPrinterName = pwszCopy;
    InsertElementSkiplist(&PrinterList, pPrinter);
    return ERROR_SUCCESS;
}

BOOL WINAPI
LocalSetPrinter(HANDLE hPrinter, DWORD Level, PBYTE pPrinterInfo, DWORD Command)
{
    BOOL bLists = FALSE;
    DWORD dwErrorCode = ERROR_SUCCESS;
    HKEY hKey = NULL;
    PDEVMODEW pDevMode = NULL;
    PLOCAL_PORT pPort;
    PLOCAL_PRINT_PROCESSOR pPrintProcessor;
    PLOCAL_PRINTER pPrinter;
    PLOCAL_PRINTER_HANDLE pHandle = _GetPrinterHandle(hPrinter);
    PPRINTER_INFO_2W pi2;
    PPRINTER_INFO_4W pi4;
    PPRINTER_INFO_5W pi5;

    TRACE("LocalSetPrinter(%p, %lu, %p, %lu)\n", hPrinter, Level, pPrinterInfo, Command);

    if (!pHandle)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    if (Level && !pPrinterInfo)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    EnterCriticalSection(&SpoolerLock);
    pPrinter = pHandle->pPrinter;

    if (pPrinter->bDeleted)
    {
        dwErrorCode = ERROR_PRINTER_DELETED;
        goto Cleanup;
    }

    if (Level == 0)
    {
        switch (Command)
        {
            case PRINTER_CONTROL_PAUSE:
                pPrinter->dwStatus |= PRINTER_STATUS_PAUSED;
                break;

            case PRINTER_CONTROL_RESUME:
                pPrinter->dwStatus &= ~PRINTER_STATUS_PAUSED;
                break;

            case PRINTER_CONTROL_PURGE:
                _CancelAllJobs(pPrinter);
                break;

            default:
                dwErrorCode = ERROR_INVALID_PRINTER_COMMAND;
        }
        goto Cleanup;
    }

    dwErrorCode = (DWORD)RegOpenKeyExW(hPrintersKey, pPrinter->pwszPrinterName, 0, KEY_ALL_ACCESS, &hKey);
    if (dwErrorCode != ERROR_SUCCESS)
        goto Cleanup;

    switch (Level)
    {
        case 2:
            pi2 = (PPRINTER_INFO_2W)pPrinterInfo;

            // Check everything before changing anything.
            pPort = pPrinter->pPort;
            if (pi2->pPortName && *pi2->pPortName && !(pPort = FindPort(pi2->pPortName)))
            {
                dwErrorCode = ERROR_UNKNOWN_PORT;
                break;
            }

            pPrintProcessor = pPrinter->pPrintProcessor;
            if (pi2->pPrintProcessor && *pi2->pPrintProcessor && !(pPrintProcessor = FindPrintProcessor(pi2->pPrintProcessor)))
                pPrintProcessor = pPrinter->pPrintProcessor;    // See LocalAddPrinter

            if (pi2->pDatatype && *pi2->pDatatype && !FindDatatype(pPrintProcessor, pi2->pDatatype))
            {
                dwErrorCode = ERROR_INVALID_DATATYPE;
                break;
            }

            if (pi2->pPrinterName && *pi2->pPrinterName && pi2->pPrinterName[0] != L'\\' &&
                wcscmp(pi2->pPrinterName, pPrinter->pwszPrinterName) != 0)
            {
                dwErrorCode = _RenamePrinter(pPrinter, pi2->pPrinterName, &hKey);
                if (dwErrorCode != ERROR_SUCCESS)
                    break;
                bLists = TRUE;
            }

            if (pPort != pPrinter->pPort)
            {
                pPrinter->pPort = pPort;
                _SetString(hKey, L"Port", pPort->pwszName);
                bLists = TRUE;
            }

            pPrinter->pPrintProcessor = pPrintProcessor;
            _SetString(hKey, L"Print Processor", pPrintProcessor->pwszName);
            pPrinter->dwAttributes = pi2->Attributes | PRINTER_ATTRIBUTE_LOCAL;
            _SetDword(hKey, L"Attributes", pPrinter->dwAttributes);

            if (!_ReplaceString(hKey, L"Description", &pPrinter->pwszDescription, pi2->pComment) ||
                !_ReplaceString(hKey, L"Location", &pPrinter->pwszLocation, pi2->pLocation) ||
                (pi2->pDriverName && *pi2->pDriverName && !_ReplaceString(hKey, L"Printer Driver", &pPrinter->pwszPrinterDriver, pi2->pDriverName)) ||
                (pi2->pDatatype && *pi2->pDatatype && !_ReplaceString(hKey, L"Datatype", &pPrinter->pwszDefaultDatatype, pi2->pDatatype)))
            {
                dwErrorCode = ERROR_NOT_ENOUGH_MEMORY;
            }

            pDevMode = pi2->pDevMode;
            break;

        case 3:     // Security: everybody at a home PC may print.
        case 7:     // Directory service: there is none.
            break;

        case 4:
            pi4 = (PPRINTER_INFO_4W)pPrinterInfo;
            pPrinter->dwAttributes = pi4->Attributes | PRINTER_ATTRIBUTE_LOCAL;
            _SetDword(hKey, L"Attributes", pPrinter->dwAttributes);
            break;

        case 5:
            pi5 = (PPRINTER_INFO_5W)pPrinterInfo;
            pPort = (pi5->pPortName && *pi5->pPortName) ? FindPort(pi5->pPortName) : pPrinter->pPort;
            if (!pPort)
            {
                dwErrorCode = ERROR_UNKNOWN_PORT;
                break;
            }

            bLists = (pPort != pPrinter->pPort);
            pPrinter->pPort = pPort;
            pPrinter->dwAttributes = pi5->Attributes | PRINTER_ATTRIBUTE_LOCAL;
            _SetString(hKey, L"Port", pPort->pwszName);
            _SetDword(hKey, L"Attributes", pPrinter->dwAttributes);
            break;

        case 6:
            // What the printer is up to right now. Pausing is ours, the rest is for the port to say.
            pPrinter->dwStatus = (pPrinter->dwStatus & (PRINTER_STATUS_PAUSED | PRINTER_STATUS_PENDING_DELETION)) |
                                 (((PPRINTER_INFO_6)pPrinterInfo)->dwStatus & ~(PRINTER_STATUS_PAUSED | PRINTER_STATUS_PENDING_DELETION));
            break;

        case 8:
        case 9:
            pDevMode = ((PPRINTER_INFO_9W)pPrinterInfo)->pDevMode;
            if (!pDevMode)
                dwErrorCode = ERROR_INVALID_PARAMETER;
            break;

        default:
            dwErrorCode = ERROR_INVALID_LEVEL;
    }

    if (dwErrorCode == ERROR_SUCCESS && pDevMode)
    {
        PDEVMODEW pCopy = DuplicateDevMode(pDevMode);
        if (pCopy)
        {
            DllFreeSplMem(pPrinter->pDefaultDevMode);
            pPrinter->pDefaultDevMode = pCopy;
            _WriteDevMode(hKey, pCopy);
        }
        else
        {
            dwErrorCode = ERROR_NOT_ENOUGH_MEMORY;
        }
    }

    if (bLists)
        _SyncAllUsers();

Cleanup:
    if (hKey)
        RegCloseKey(hKey);

    LeaveCriticalSection(&SpoolerLock);

    if (bLists)
        PostMessageW(HWND_BROADCAST, WM_DEVMODECHANGE, 0, 0);

    if (dwErrorCode != ERROR_SUCCESS)
        ERR("SetPrinter level %lu, command %lu failed with error %lu!\n", Level, Command, dwErrorCode);

    SetLastError(dwErrorCode);
    return (dwErrorCode == ERROR_SUCCESS);
}

BOOL WINAPI
LocalAbortPrinter(HANDLE hPrinter)
{
    PLOCAL_HANDLE pLocalHandle = (PLOCAL_HANDLE)hPrinter;
    PLOCAL_PRINTER_HANDLE pHandle;

    // A port only has to be told that there is nothing more to come.
    if (pLocalHandle && pLocalHandle->HandleType == HandleType_Port)
        return LocalEndDocPrinter(hPrinter);

    pHandle = _GetPrinterHandle(hPrinter);
    if (!pHandle)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    EnterCriticalSection(&SpoolerLock);

    if (pHandle->bStartedDoc && pHandle->pJob)
        CancelJob(pHandle->pJob);

    pHandle->bStartedDoc = FALSE;
    pHandle->pJob = NULL;

    LeaveCriticalSection(&SpoolerLock);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI
LocalResetPrinter(HANDLE hPrinter, PPRINTER_DEFAULTSW pDefault)
{
    DWORD dwErrorCode = ERROR_SUCCESS;
    PDEVMODEW pDevMode;
    PLOCAL_PRINTER_HANDLE pHandle = _GetPrinterHandle(hPrinter);
    PWSTR pwszDatatype;

    if (!pHandle)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    if (!pDefault)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    EnterCriticalSection(&SpoolerLock);

    // NULL means "leave it", -1 means "back to the default of the printer".
    if (pDefault->pDatatype)
    {
        pwszDatatype = (pDefault->pDatatype == (PWSTR)-1) ? pHandle->pPrinter->pwszDefaultDatatype : pDefault->pDatatype;
        if (FindDatatype(pHandle->pPrinter->pPrintProcessor, pwszDatatype))
        {
            pwszDatatype = AllocSplStr(pwszDatatype);
            DllFreeSplStr(pHandle->pwszDatatype);
            pHandle->pwszDatatype = pwszDatatype;
        }
        else
        {
            dwErrorCode = ERROR_INVALID_DATATYPE;
        }
    }

    if (dwErrorCode == ERROR_SUCCESS && pDefault->pDevMode)
    {
        pDevMode = DuplicateDevMode((pDefault->pDevMode == (PDEVMODEW)-1) ? pHandle->pPrinter->pDefaultDevMode : pDefault->pDevMode);
        DllFreeSplMem(pHandle->pDevMode);
        pHandle->pDevMode = pDevMode;
    }

    LeaveCriticalSection(&SpoolerLock);
    SetLastError(dwErrorCode);
    return (dwErrorCode == ERROR_SUCCESS);
}

/* LOCKED ENTRY POINTS *******************************************************/

#define LOCKED(Name, Params, Args)              \
BOOL WINAPI Locked##Name Params                 \
{                                               \
    BOOL bResult;                               \
    DWORD dwErrorCode;                          \
                                                \
    EnterCriticalSection(&SpoolerLock);         \
    bResult = Name Args;                        \
    dwErrorCode = GetLastError();               \
    LeaveCriticalSection(&SpoolerLock);         \
    SetLastError(dwErrorCode);                  \
    return bResult;                             \
}

LOCKED(LocalOpenPrinter, (PWSTR a, HANDLE* b, PPRINTER_DEFAULTSW c), (a, b, c))
LOCKED(LocalSetJob, (HANDLE a, DWORD b, DWORD c, PBYTE d, DWORD e), (a, b, c, d, e))
LOCKED(LocalGetJob, (HANDLE a, DWORD b, DWORD c, PBYTE d, DWORD e, LPDWORD f), (a, b, c, d, e, f))
LOCKED(LocalEnumJobs, (HANDLE a, DWORD b, DWORD c, DWORD d, PBYTE e, DWORD f, LPDWORD g, LPDWORD h), (a, b, c, d, e, f, g, h))
LOCKED(LocalGetPrinter, (HANDLE a, DWORD b, LPBYTE c, DWORD d, LPDWORD e), (a, b, c, d, e))
LOCKED(LocalAddJob, (HANDLE a, DWORD b, LPBYTE c, DWORD d, LPDWORD e), (a, b, c, d, e))
LOCKED(LocalScheduleJob, (HANDLE a, DWORD b), (a, b))
LOCKED(LocalClosePrinter, (HANDLE a), (a))
LOCKED(LocalEnumPorts, (PWSTR a, DWORD b, PBYTE c, DWORD d, PDWORD e, PDWORD f), (a, b, c, d, e, f))
LOCKED(LocalAddPortEx, (PWSTR a, DWORD b, PBYTE c, PWSTR d), (a, b, c, d))
LOCKED(LocalGetPrinterDriver, (HANDLE a, LPWSTR b, DWORD c, LPBYTE d, DWORD e, LPDWORD f), (a, b, c, d, e, f))
LOCKED(LocalGetPrinterDriverEx, (HANDLE a, LPWSTR b, DWORD c, LPBYTE d, DWORD e, LPDWORD f, DWORD g, DWORD h, PDWORD i, PDWORD j), (a, b, c, d, e, f, g, h, i, j))

BOOL WINAPI
LockedLocalEnumPrinters(DWORD Flags, LPWSTR Name, DWORD Level, LPBYTE pPrinterEnum, DWORD cbBuf, LPDWORD pcbNeeded, LPDWORD pcReturned)
{
    BOOL bResult;
    DWORD dwErrorCode;

    EnterCriticalSection(&SpoolerLock);
    SyncCurrentUser();
    bResult = LocalEnumPrinters(Flags, Name, Level, pPrinterEnum, cbBuf, pcbNeeded, pcReturned);
    dwErrorCode = GetLastError();
    LeaveCriticalSection(&SpoolerLock);
    SetLastError(dwErrorCode);
    return bResult;
}
