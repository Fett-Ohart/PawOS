/*
 * PROJECT:     ReactOS Local Spooler
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Main functions
 * COPYRIGHT:   Copyright 2015-2017 Colin Finck (colin@reactos.org)
 */

#include "precomp.h"

// Global Variables
HKEY hPrintKey = NULL;
HKEY hPrintersKey = NULL;
static BOOL bSpoolDirectoryUsable;
WCHAR wszJobDirectory[MAX_PATH];
DWORD cchJobDirectory;
WCHAR wszSpoolDirectory[MAX_PATH];
DWORD cchSpoolDirectory;

// Global Constants
#include <prtprocenv.h>

/** This is what the Spooler of Windows Server 2003 returns (for example using GetPrinterDataExW, SPLREG_MAJOR_VERSION/SPLREG_MINOR_VERSION) */
const DWORD dwSpoolerMajorVersion = 3;
const DWORD dwSpoolerMinorVersion = 0;

const WCHAR wszDefaultDocumentName[] = L"Local Downlevel Document";

PCWSTR wszPrintProviderInfo[3] = {
    L"Windows NT Local Print Providor",     // Name
    L"Locally connected Printers",          // Comment
    L"Windows NT Local Printers"            // Description
};

// Local Constants
static const PRINTPROVIDOR _PrintProviderFunctions = {
    LockedLocalOpenPrinter,                           // fpOpenPrinter
    LockedLocalSetJob,                                // fpSetJob
    LockedLocalGetJob,                                // fpGetJob
    LockedLocalEnumJobs,                              // fpEnumJobs
    LocalAddPrinter,                                       // fpAddPrinter
    LocalDeletePrinter,                                       // fpDeletePrinter
    LocalSetPrinter,                                       // fpSetPrinter
    LockedLocalGetPrinter,                            // fpGetPrinter
    LockedLocalEnumPrinters,                          // fpEnumPrinters
    LocalAddPrinterDriver,                      // fpAddPrinterDriver
    LocalEnumPrinterDrivers,                    // fpEnumPrinterDrivers
    LockedLocalGetPrinterDriver,                      // fpGetPrinterDriver
    LocalGetPrinterDriverDirectory,             // fpGetPrinterDriverDirectory
    NULL,                                       // fpDeletePrinterDriver
    NULL,                                       // fpAddPrintProcessor
    LocalEnumPrintProcessors,                   // fpEnumPrintProcessors
    LocalGetPrintProcessorDirectory,            // fpGetPrintProcessorDirectory
    NULL,                                       // fpDeletePrintProcessor
    LocalEnumPrintProcessorDatatypes,           // fpEnumPrintProcessorDatatypes
    LocalStartDocPrinter,                       // fpStartDocPrinter
    LocalStartPagePrinter,                      // fpStartPagePrinter
    LocalWritePrinter,                          // fpWritePrinter
    LocalEndPagePrinter,                        // fpEndPagePrinter
    LocalAbortPrinter,                                       // fpAbortPrinter
    LocalReadPrinter,                           // fpReadPrinter
    LocalEndDocPrinter,                         // fpEndDocPrinter
    LockedLocalAddJob,                                // fpAddJob
    LockedLocalScheduleJob,                           // fpScheduleJob
    LocalGetPrinterData,                        // fpGetPrinterData
    LocalSetPrinterData,                        // fpSetPrinterData
    NULL,                                       // fpWaitForPrinterChange
    LockedLocalClosePrinter,                          // fpClosePrinter
    LocalAddForm,                               // fpAddForm
    LocalDeleteForm,                            // fpDeleteForm
    LocalGetForm,                               // fpGetForm
    LocalSetForm,                               // fpSetForm
    LocalEnumForms,                             // fpEnumForms
    LocalEnumMonitors,                          // fpEnumMonitors
    LockedLocalEnumPorts,                             // fpEnumPorts
    LocalAddPort,                               // fpAddPort
    LocalConfigurePort,                         // fpConfigurePort
    LocalDeletePort,                            // fpDeletePort
    NULL,                                       // fpCreatePrinterIC
    NULL,                                       // fpPlayGdiScriptOnPrinterIC
    NULL,                                       // fpDeletePrinterIC
    NULL,                                       // fpAddPrinterConnection
    NULL,                                       // fpDeletePrinterConnection
    LocalPrinterMessageBox,                     // fpPrinterMessageBox
    LocalAddMonitor,                            // fpAddMonitor
    LocalDeleteMonitor,                         // fpDeleteMonitor
    LocalResetPrinter,                                       // fpResetPrinter
    LockedLocalGetPrinterDriverEx,                    // fpGetPrinterDriverEx
    NULL,                                       // fpFindFirstPrinterChangeNotification
    NULL,                                       // fpFindClosePrinterChangeNotification
    LockedLocalAddPortEx,                             // fpAddPortEx
    NULL,                                       // fpShutDown
    NULL,                                       // fpRefreshPrinterChangeNotification
    NULL,                                       // fpOpenPrinterEx
    LocalAddPrinterEx,                                       // fpAddPrinterEx
    LocalSetPort,                               // fpSetPort
    NULL,                                       // fpEnumPrinterData
    NULL,                                       // fpDeletePrinterData
    NULL,                                       // fpClusterSplOpen
    NULL,                                       // fpClusterSplClose
    NULL,                                       // fpClusterSplIsAlive
    LocalSetPrinterDataEx,                      // fpSetPrinterDataEx
    LocalGetPrinterDataEx,                      // fpGetPrinterDataEx
    NULL,                                       // fpEnumPrinterDataEx
    NULL,                                       // fpEnumPrinterKey
    NULL,                                       // fpDeletePrinterDataEx
    NULL,                                       // fpDeletePrinterKey
    NULL,                                       // fpSeekPrinter
    NULL,                                       // fpDeletePrinterDriverEx
    NULL,                                       // fpAddPerMachineConnection
    NULL,                                       // fpDeletePerMachineConnection
    NULL,                                       // fpEnumPerMachineConnections
    LocalXcvData,                               // fpXcvData
    LocalAddPrinterDriverEx,                    // fpAddPrinterDriverEx
    NULL,                                       // fpSplReadPrinter
    NULL,                                       // fpDriverUnloadComplete
    LocalGetSpoolFileInfo,                      // fpGetSpoolFileInfo
    LocalCommitSpoolData,                       // fpCommitSpoolData
    LocalCloseSpoolFileHandle,                  // fpCloseSpoolFileHandle
    NULL,                                       // fpFlushPrinter
    NULL,                                       // fpSendRecvBidiData
    NULL,                                       // fpAddDriverCatalog
};

/** Whether files can be made in the directory. Makes the directory if it isn't there yet. */
static BOOL
_IsUsableDirectory(PCWSTR pwszDirectory)
{
    BOOL bUsable;
    DWORD cbWritten;
    HANDLE hFile;
    WCHAR wszFile[MAX_PATH + 16];

    // Take the disk's word for nothing: only bytes that were really written count.
    CreateDirectoryW(pwszDirectory, NULL);
    StringCchPrintfW(wszFile, _countof(wszFile), L"%s\\00000.TMP", pwszDirectory);
    hFile = CreateFileW(wszFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;

    bUsable = WriteFile(hFile, "", 1, &cbWritten, NULL) && cbWritten == 1;
    CloseHandle(hFile);
    return DeleteFileW(wszFile) && bUsable;
}

/**
 * @name ChooseJobDirectory
 *
 * Makes sure that new print jobs go to a place where files can be written.
 * The live CD can't keep any next to the system, but there is always a place for temporary ones.
 * That one may turn up later than the spooler, so this is called before every new job.
 */
void
ChooseJobDirectory(void)
{
    static BOOL bChosen = FALSE;

    HKEY hKey;
    WCHAR wszTemp[MAX_PATH] = L"";
    DWORD cbTemp = sizeof(wszTemp) - sizeof(WCHAR);
    WCHAR wszTempDirectory[MAX_PATH];

    if (bChosen)
        return;

    if (_IsUsableDirectory(wszJobDirectory))
    {
        bChosen = TRUE;
        return;
    }

    // Our own environment is as old as this process, the registry knows the current place.
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment", 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return;

    RegQueryValueExW(hKey, L"TEMP", NULL, NULL, (PBYTE)wszTemp, &cbTemp);
    RegCloseKey(hKey);

    cbTemp = ExpandEnvironmentStringsW(wszTemp, wszTempDirectory, _countof(wszTempDirectory));
    if (cbTemp <= 1 || cbTemp > _countof(wszTempDirectory))
        return;

    // Port monitors and print processors in this process use the temporary directory too.
    SetEnvironmentVariableW(L"TEMP", wszTempDirectory);
    SetEnvironmentVariableW(L"TMP", wszTempDirectory);

    if (FAILED(StringCchCatW(wszTempDirectory, _countof(wszTempDirectory), L"\\PRINTERS")) || !_IsUsableDirectory(wszTempDirectory))
    {
        ERR("There is no place for print jobs, neither \"%S\" nor \"%S\"\n", wszJobDirectory, wszTempDirectory);
        return;
    }

    CopyMemory(wszJobDirectory, wszTempDirectory, sizeof(wszJobDirectory));
    cchJobDirectory = (DWORD)wcslen(wszJobDirectory);
    bChosen = TRUE;
}

/**
 * @name GetDriverRoot
 *
 * Returns the directory which has the "drivers" folder in it. That's "%SystemRoot%\system32\spool", or on the live CD
 * the place for temporary files.
 */
void
GetDriverRoot(PWSTR pwszPath, DWORD cchPath)
{
    PWSTR p;

    if (!bSpoolDirectoryUsable)
    {
        ChooseJobDirectory();
        StringCchCopyW(pwszPath, cchPath, wszJobDirectory);
        p = wcsrchr(pwszPath, L'\\');
        if (p && _wcsnicmp(pwszPath, wszSpoolDirectory, cchSpoolDirectory))
        {
            *p = 0;
            return;
        }
    }

    StringCchCopyW(pwszPath, cchPath, wszSpoolDirectory);
}

static BOOL
_InitializeLocalSpooler(void)
{
    const WCHAR wszPrintersPath[] = L"\\PRINTERS";
    const DWORD cchPrintersPath = _countof(wszPrintersPath) - 1;
    const WCHAR wszSpoolPath[] = L"\\spool";
    const DWORD cchSpoolPath = _countof(wszSpoolPath) - 1;
    const WCHAR wszSymbolicLinkValue[] = L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Print\\Printers";
    const DWORD cbSymbolicLinkValue = sizeof(wszSymbolicLinkValue) - sizeof(WCHAR);

    BOOL bReturnValue = FALSE;
    DWORD cbData;
    DWORD dwErrorCode;
    HKEY hKey = NULL;

    // On startup, always create a volatile symbolic link in the registry if it doesn't exist yet.
    //   "SYSTEM\CurrentControlSet\Control\Print\Printers" -> "SOFTWARE\Microsoft\Windows NT\CurrentVersion\Print\Printers"
    //
    // According to https://learn.microsoft.com/en-us/archive/msdn-technet-forums/a683ab54-c43c-4ebe-af8f-1f7a65af2a51
    // this is needed when having >900 printers to work around a size limit of the SYSTEM registry hive.
    dwErrorCode = (DWORD)RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Print\\Printers", 0, NULL, REG_OPTION_VOLATILE | REG_OPTION_CREATE_LINK, KEY_CREATE_LINK | KEY_SET_VALUE, NULL, &hKey, NULL);
    if (dwErrorCode == ERROR_SUCCESS)
    {
        // Note that wszSymbolicLink has to be stored WITHOUT the terminating null character for the symbolic link to work!
        // See cbSymbolicLinkValue above.
        dwErrorCode = (DWORD)RegSetValueExW(hKey, L"SymbolicLinkValue", 0, REG_LINK, (PBYTE)wszSymbolicLinkValue, cbSymbolicLinkValue);
        if (dwErrorCode != ERROR_SUCCESS)
        {
            ERR("RegSetValueExW failed for the Printers symlink with error %lu!\n", dwErrorCode);
            goto Cleanup;
        }
    }
    else if (dwErrorCode != ERROR_ALREADY_EXISTS)
    {
        ERR("RegCreateKeyExW failed for the Printers symlink with error %lu!\n", dwErrorCode);
        goto Cleanup;
    }

    // Open some registry keys and leave them open. We need them multiple times throughout the Local Spooler.
    dwErrorCode = (DWORD)RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Print", 0, KEY_ALL_ACCESS, &hPrintKey);
    if (dwErrorCode != ERROR_SUCCESS)
    {
        ERR("RegOpenKeyExW failed for \"Print\" with error %lu!\n", dwErrorCode);
        goto Cleanup;
    }

    dwErrorCode = (DWORD)RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Print\\Printers", 0, KEY_ALL_ACCESS, &hPrintersKey);
    if (dwErrorCode != ERROR_SUCCESS)
    {
        ERR("RegOpenKeyExW failed for \"Printers\" with error %lu!\n", dwErrorCode);
        goto Cleanup;
    }

    // Construct the path to "%SystemRoot%\system32\spool".
    // Forget about length checks here. If this doesn't fit into MAX_PATH, our OS has more serious problems...
    cchSpoolDirectory = GetSystemDirectoryW(wszSpoolDirectory, MAX_PATH);
    CopyMemory(&wszSpoolDirectory[cchSpoolDirectory], wszSpoolPath, (cchSpoolPath + 1) * sizeof(WCHAR));
    cchSpoolDirectory += cchSpoolPath;

    // The live CD can't keep anything there. Find out now, while nobody is impersonated.
    bSpoolDirectoryUsable = _IsUsableDirectory(wszSpoolDirectory);

    // Query the job directory.
    cbData = sizeof(wszJobDirectory);
    dwErrorCode = (DWORD)RegQueryValueExW(hPrintersKey, SPLREG_DEFAULT_SPOOL_DIRECTORY, NULL, NULL, (PBYTE)wszJobDirectory, &cbData);
    if (dwErrorCode == ERROR_SUCCESS)
    {
        cchJobDirectory = cbData / sizeof(WCHAR) - 1;
    }
    else if (dwErrorCode == ERROR_FILE_NOT_FOUND)
    {
        // Use the default "%SystemRoot%\system32\spool\PRINTERS".
        CopyMemory(wszJobDirectory, wszSpoolDirectory, cchSpoolDirectory * sizeof(WCHAR));
        CopyMemory(&wszJobDirectory[cchSpoolDirectory], wszPrintersPath, (cchPrintersPath + 1) * sizeof(WCHAR));
        cchJobDirectory = cchSpoolDirectory + cchPrintersPath;

        // Save this for next time.
        RegSetValueExW(hPrintersKey, SPLREG_DEFAULT_SPOOL_DIRECTORY, 0, REG_SZ, (PBYTE)wszJobDirectory, (cchJobDirectory + 1) * sizeof(WCHAR));
    }
    else
    {
        ERR("RegQueryValueExW failed for \"%S\" with error %lu!\n", SPLREG_DEFAULT_SPOOL_DIRECTORY, dwErrorCode);
        goto Cleanup;
    }

    // Initialize all lists.
    if (!InitializePrintMonitorList())
        goto Cleanup;

    if (!InitializePortList())
        goto Cleanup;

    if (!InitializePrintProcessorList())
        goto Cleanup;

    if (!InitializePrinterList())
        goto Cleanup;

    if (!InitializeGlobalJobList())
        goto Cleanup;

    if (!InitializeFormList())
        goto Cleanup;

    if (!InitializePrinterDrivers())
        goto Cleanup;

    // Local Spooler Initialization finished successfully!
    bReturnValue = TRUE;

Cleanup:
    if (hKey)
        RegCloseKey(hKey);

    return bReturnValue;
}

BOOL WINAPI
DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
    switch (fdwReason)
    {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(hinstDLL);
            InitializeCriticalSection(&SpoolerLock);
            return _InitializeLocalSpooler();

        default:
            return TRUE;
    }
}

BOOL WINAPI
InitializePrintProvidor(LPPRINTPROVIDOR pPrintProvidor, DWORD cbPrintProvidor, LPWSTR pFullRegistryPath)
{
    TRACE("InitializePrintProvidor(%p, %lu, %S)\n", pPrintProvidor, cbPrintProvidor, pFullRegistryPath);

    CopyMemory(pPrintProvidor, &_PrintProviderFunctions, min(cbPrintProvidor, sizeof(PRINTPROVIDOR)));

    SetLastError(ERROR_SUCCESS);
    return TRUE;
}
