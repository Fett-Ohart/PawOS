/*
 * PROJECT:     PawOS print system
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Runs the printer driver of a printer's maker
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * Windows printer drivers draw. PawOS already has drawn the page when a job reaches the spooler, so there is only one
 * thing left to draw with them: that picture. This program loads the driver, gives it the drawing functions it asks
 * Windows for (Eng...), shows it the pages, and catches what it wants to send to the printer.
 *
 * It is a program of its own, so whatever the driver does, the spooler and the user's programs go on.
 *
 *   makerprn caps "Printer"                     asks the driver what the printer can do, and keeps it for the others
 *   makerprn print "Printer" pages.pwg 5 "Name" writes the pages in the printer's language to the standard output.
 *                                               With job: instead of the file it takes job 5 out of the queue
 *   makerprn settings "Printer" [window]        shows the maker's own settings window
 *   makerprn install "driver.inf" [model=...] [id=...] [port=...] [name=...]
 *                                               installs a driver and the printer it is for. port=- leaves the printer out
 *   makerprn attach [port]                      gives printers on the cable the installed driver of their maker
 *
 * With -v in front it tells what goes on between it and the driver.
 */

#include "makerprn.h"
#include "install.h"

static struct
{
    HANDLE hPrinter;
    HMODULE hDriver;
    PFN apfn[INDEX_LAST];
    DHPDEV dhpdev;
    GDIINFO gdi;
    DEVINFO di;
    HSURF hsurf;
    SURFOBJ *pso;
    FILE *out;
    ULONGLONG cbOut;
    PWSTR pwszPrinter, pwszJob;
    DWORD dwJob;
    PDEVMODEW pdm;
    HMODULE hConfig;
    LONG (WINAPI *pfnPropertySheets)(PPROPSHEETUI_INFO, LPARAM);
    DWORD (WINAPI *pfnCapabilities)(HANDLE, PWSTR, WORD, PVOID, PDEVMODEW);
    WCHAR wszFolder[MAX_PATH], wszDriver[MAX_PATH], wszConfig[MAX_PATH], wszData[MAX_PATH], wszName[MAX_PATH];
} Host;


BOOL bVerbose;

#define DRV(name) ((PFN_##name)Host.apfn[INDEX_##name])

VOID
Say(const char *pszFormat, ...)
{
    char szLine[1024];
    va_list args;

    va_start(args, pszFormat);
    _vsnprintf(szLine, sizeof(szLine) - 2, pszFormat, args);
    va_end(args);
    szLine[sizeof(szLine) - 2] = 0;
    strcat(szLine, "\n");
    fputs(szLine, stderr);
    /* Nobody sees the above when the spooler started us */
    OutputDebugStringA(szLine);
}

/* WHAT THE DRIVER ASKS THE SPOOLER FOR **************************************/

static BOOL WINAPI
HostWritePrinter(HANDLE hPrinter, LPVOID pv, DWORD cb, LPDWORD pcbWritten)
{
    Trace("WritePrinter(%lu)", cb);
    *pcbWritten = (DWORD)fwrite(pv, 1, cb, Host.out);
    Host.cbOut += *pcbWritten;
    return *pcbWritten == cb;
}

/* Drivers look for their own job, and stop if it isn't there or if somebody cancelled it. To them it is the only one */
static BOOL
AnswerJob(DWORD dwLevel, LPBYTE pj, DWORD cb, LPDWORD pcbNeeded)
{
    SYSTEMTIME st;
    WCHAR *pwsz;
    DWORD cbInfo, cbNeeded;
    static const WCHAR wszUser[] = L"User", wszType[] = L"RAW", wszProcessor[] = L"winprint";
    ULONG cchPrinter = wcslen(Host.pwszPrinter) + 1, cchName = wcslen(Host.pwszJob) + 1;

    cbInfo = dwLevel == 1 ? sizeof(JOB_INFO_1W) : dwLevel == 2 ? sizeof(JOB_INFO_2W) : 0;
    if (!cbInfo)
    {
        SetLastError(ERROR_INVALID_LEVEL);
        return FALSE;
    }
    cbNeeded = cbInfo + (cchPrinter + cchName) * sizeof(WCHAR) + sizeof(wszUser) + sizeof(wszType) +
               sizeof(wszProcessor);
    if (pcbNeeded) *pcbNeeded = cbNeeded;
    if (!pj || cb < cbNeeded)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }

    ZeroMemory(pj, cbNeeded);
    GetSystemTime(&st);
    pwsz = (PWSTR)(pj + cbInfo);
#define ADD(field, from, cch) (field = pwsz, memcpy(pwsz, from, (cch) * sizeof(WCHAR)), pwsz += (cch))
    if (dwLevel == 1)
    {
        JOB_INFO_1W *p = (PVOID)pj;
        p->JobId = Host.dwJob;
        ADD(p->pPrinterName, Host.pwszPrinter, cchPrinter);
        ADD(p->pDocument, Host.pwszJob, cchName);
        ADD(p->pUserName, wszUser, ARRAYSIZE(wszUser));
        ADD(p->pDatatype, wszType, ARRAYSIZE(wszType));
        p->Status = JOB_STATUS_PRINTING;
        p->Position = 1;
        p->Submitted = st;
    }
    else
    {
        JOB_INFO_2W *p = (PVOID)pj;
        p->JobId = Host.dwJob;
        ADD(p->pPrinterName, Host.pwszPrinter, cchPrinter);
        ADD(p->pDocument, Host.pwszJob, cchName);
        ADD(p->pUserName, wszUser, ARRAYSIZE(wszUser));
        ADD(p->pDatatype, wszType, ARRAYSIZE(wszType));
        ADD(p->pPrintProcessor, wszProcessor, ARRAYSIZE(wszProcessor));
        p->pNotifyName = p->pUserName;
        p->pDevMode = Host.pdm;
        p->Status = JOB_STATUS_PRINTING;
        p->Position = 1;
        p->Submitted = st;
    }
#undef ADD
    return TRUE;
}

static BOOL WINAPI
HostGetJob(HANDLE hPrinter, DWORD dwJob, DWORD dwLevel, LPBYTE pj, DWORD cb, LPDWORD pcbNeeded)
{
    Trace("GetJob(%lu, level %lu)", dwJob, dwLevel);
    return AnswerJob(dwLevel, pj, cb, pcbNeeded);
}

static BOOL WINAPI
HostEnumJobs(HANDLE hPrinter, DWORD dwFirst, DWORD cJobs, DWORD dwLevel, LPBYTE pj, DWORD cb, LPDWORD pcbNeeded,
             LPDWORD pcReturned)
{
    Trace("EnumJobs(from %lu, %lu, level %lu)", dwFirst, cJobs, dwLevel);
    *pcReturned = 0;
    if (dwFirst > 0)
    {
        *pcbNeeded = 0;
        return TRUE;
    }
    if (!AnswerJob(dwLevel, pj, cb, pcbNeeded))
        return FALSE;
    *pcReturned = 1;
    return TRUE;
}

static BOOL WINAPI HostSetJob(HANDLE hPrinter, DWORD dwJob, DWORD dwLevel, LPBYTE pj, DWORD dwCommand) { return TRUE; }

/* To all others the driver of every printer is PawOS's own. Only the maker's code gets to hear the truth */
static BOOL WINAPI
HostGetPrinterDriver(HANDLE hPrinter, LPWSTR pwszEnvironment, DWORD dwLevel, LPBYTE pj, DWORD cb, LPDWORD pcbNeeded)
{
    static const DWORD acb[] = { 0, sizeof(DRIVER_INFO_1W), sizeof(DRIVER_INFO_2W), sizeof(DRIVER_INFO_3W),
                                 sizeof(DRIVER_INFO_4W), sizeof(DRIVER_INFO_5W), sizeof(DRIVER_INFO_6W), 0,
                                 sizeof(DRIVER_INFO_8W) };
    DRIVER_INFO_3W *p = (PVOID)pj;
    WCHAR *pwsz;
    DWORD cbNeeded;

    if (dwLevel >= ARRAYSIZE(acb) || !acb[dwLevel])
    {
        SetLastError(ERROR_INVALID_LEVEL);
        return FALSE;
    }
    cbNeeded = acb[dwLevel] + (wcslen(Host.wszName) + wcslen(Host.wszDriver) + wcslen(Host.wszData) +
                               wcslen(Host.wszConfig) + 8) * sizeof(WCHAR) + sizeof(ENVIRONMENT);
    if (pcbNeeded) *pcbNeeded = cbNeeded;
    if (!pj || cb < cbNeeded)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }

    ZeroMemory(pj, cbNeeded);
    pwsz = (PWSTR)(pj + acb[dwLevel]);
#define ADD(field, from) (wcscpy(pwsz, from), field = pwsz, pwsz += wcslen(pwsz) + 1)
    if (dwLevel == 1)
    {
        ADD(((DRIVER_INFO_1W*)pj)->pName, Host.wszName);
        return TRUE;
    }
    /* The bigger ones all start the same way */
    p->cVersion = 3;
    ADD(p->pName, Host.wszName);
    ADD(p->pEnvironment, ENVIRONMENT);
    ADD(p->pDriverPath, Host.wszDriver);
    ADD(p->pDataFile, Host.wszData);
    ADD(p->pConfigFile, Host.wszConfig);
#undef ADD
    return TRUE;
}

static LONG WINAPI
HostDocumentProperties(HWND hwnd, HANDLE hPrinter, LPWSTR pwszName, PDEVMODEW pdmOut, PDEVMODEW pdmIn, DWORD fMode)
{
    DOCUMENTPROPERTYHEADER dph;

    ZeroMemory(&dph, sizeof(dph));
    dph.cbSize = sizeof(dph);
    dph.hPrinter = hPrinter ? hPrinter : Host.hPrinter;
    dph.pszPrinterName = pwszName ? pwszName : Host.pwszPrinter;
    dph.pdmIn = pdmIn;
    dph.pdmOut = fMode ? pdmOut : NULL;
    dph.fMode = fMode & ~DM_PROMPT;
    if (!Host.pfnPropertySheets)
        return -1;
    if (fMode && pdmOut)
    {
        /* It wants to know how much room there is */
        LONG cb = HostDocumentProperties(NULL, hPrinter, pwszName, NULL, NULL, 0);
        if (cb <= 0) return cb;
        dph.cbOut = cb;
    }
    return Host.pfnPropertySheets(NULL, (LPARAM)&dph);
}

static DWORD WINAPI
HostDeviceCapabilities(LPCWSTR pwszPrinter, LPCWSTR pwszPort, WORD wCapability, LPWSTR pOut, const DEVMODEW *pdm)
{
    if (!Host.pfnCapabilities)
        return (DWORD)-1;
    return Host.pfnCapabilities(Host.hPrinter, Host.pwszPrinter, wCapability, pOut, (PDEVMODEW)pdm);
}

/* Drivers load and unload the same files hundreds of times. Whatever was there once stays */
static HMODULE WINAPI
HostLoadLibraryEx(LPCWSTR pwszFile, HANDLE hFile, DWORD dwFlags)
{
    static HMODULE ahKept[64];
    static LONG cKept;
    HMODULE hModule = LoadLibraryExW(pwszFile, hFile, dwFlags), hAgain;
    DWORD dwError = GetLastError();
    LONG i;

    if (!hModule)
    {
        Trace("LoadLibraryEx(%S, %lx): %lu", pwszFile, dwFlags, dwError);
    }
    else if (!(dwFlags & (LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)))
    {
        for (i = 0; i < min(cKept, (LONG)ARRAYSIZE(ahKept)) && ahKept[i] != hModule; i++);
        if (i == cKept && i < ARRAYSIZE(ahKept) &&
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                               (PCWSTR)hModule, &hAgain))
        {
            Trace("Loaded %S", pwszFile);
            i = InterlockedIncrement(&cKept) - 1;
            if (i < ARRAYSIZE(ahKept)) ahKept[i] = hModule;
        }
    }
    SetLastError(dwError);
    return hModule;
}

static HANDLE WINAPI
HostFindFirstFile(LPCWSTR pwszFile, LPWIN32_FIND_DATAW pFind)
{
    HANDLE hFind = FindFirstFileW(pwszFile, pFind);

    if (hFind == INVALID_HANDLE_VALUE)
        Trace("FindFirstFile(%S): %lu", pwszFile, GetLastError());
    return hFind;
}

static DWORD WINAPI
HostGetFileAttributes(LPCWSTR pwszFile)
{
    DWORD dwAttributes = GetFileAttributesW(pwszFile);

    if (dwAttributes == INVALID_FILE_ATTRIBUTES)
        Trace("GetFileAttributes(%S): %lu", pwszFile, GetLastError());
    return dwAttributes;
}

static HMODULE WINAPI
HostLoadLibrary(LPCWSTR pwszFile)
{
    return HostLoadLibraryEx(pwszFile, NULL, 0);
}

static int WINAPI
HostLoadString(HINSTANCE hModule, UINT uId, LPWSTR pwsz, int cch)
{
    int cchResult = LoadStringW(hModule, uId, pwsz, cch);

    if (cchResult <= 0)
        Trace("LoadString(%p, %u): nothing, %lu", hModule, uId, GetLastError());
    return cchResult;
}

/* The driver runs with our own rights anyway */
static BOOL WINAPI HostImpersonatePrinterClient(HANDLE hToken) { return TRUE; }
static HANDLE WINAPI HostRevertToPrinterSelf(VOID) { return (HANDLE)1; }

DHPDEV
DriverDevice(VOID)
{
    return Host.dhpdev;
}

static const HOSTFN aSpoolerFns[] =
{
    { "WritePrinter", (PROC)HostWritePrinter },
    { "GetJobW", (PROC)HostGetJob },
    { "EnumJobsW", (PROC)HostEnumJobs },
    { "SetJobW", (PROC)HostSetJob },
    { "LoadLibraryExW", (PROC)HostLoadLibraryEx },
    { "LoadLibraryW", (PROC)HostLoadLibrary },
    { "FindFirstFileW", (PROC)HostFindFirstFile },
    { "GetFileAttributesW", (PROC)HostGetFileAttributes },
    { "LoadStringW", (PROC)HostLoadString },
    { "GetPrinterDriverW", (PROC)HostGetPrinterDriver },
    { "DocumentPropertiesW", (PROC)HostDocumentProperties },
    { "DeviceCapabilitiesW", (PROC)HostDeviceCapabilities },
    { "ImpersonatePrinterClient", (PROC)HostImpersonatePrinterClient },
    { "RevertToPrinterSelf", (PROC)HostRevertToPrinterSelf },
    { NULL, NULL }
};

/* LOADING *******************************************************************/

static PROC
FindHostFn(PCSTR pszName)
{
    const HOSTFN *p;

    for (p = aSpoolerFns; p->pszName; p++)
        if (!strcmp(p->pszName, pszName)) return p->pfn;
    for (p = aEngFns; p->pszName; p++)
        if (!strcmp(p->pszName, pszName)) return p->pfn;
    return NULL;
}

/* Some look their functions up themselves */
static FARPROC WINAPI
HostGetProcAddress(HMODULE hModule, LPCSTR pszName)
{
    PROC pfn;
    WCHAR wszFile[MAX_PATH], *pwsz;

    if ((ULONG_PTR)pszName > 0xFFFF && GetModuleFileNameW(hModule, wszFile, MAX_PATH))
    {
        pwsz = wcsrchr(wszFile, L'\\');
        pwsz = pwsz ? pwsz + 1 : wszFile;
        if (!_wcsicmp(pwsz, L"gdi32.dll") || !_wcsicmp(pwsz, L"winspool.drv") || !_wcsicmp(pwsz, L"spoolss.dll"))
        {
            pfn = FindHostFn(pszName);
            if (pfn) return (FARPROC)pfn;
        }
    }
    return GetProcAddress(hModule, pszName);
}

/** Puts our functions in the place of the ones that a module imports. */
static VOID
PatchImports(HMODULE hModule)
{
    PBYTE pjBase = (PBYTE)hModule;
    PIMAGE_NT_HEADERS pNt = (PIMAGE_NT_HEADERS)(pjBase + ((PIMAGE_DOS_HEADER)pjBase)->e_lfanew);
    PIMAGE_DATA_DIRECTORY pDir = &pNt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    PIMAGE_IMPORT_DESCRIPTOR pImport;
    PIMAGE_THUNK_DATA pName, pAddress;
    PCSTR pszFn;
    PROC pfn;
    DWORD dwOld;

    if (!pDir->VirtualAddress)
        return;
    for (pImport = (PVOID)(pjBase + pDir->VirtualAddress); pImport->Name; pImport++)
    {
        if (!pImport->OriginalFirstThunk)
            continue;
        pName = (PVOID)(pjBase + pImport->OriginalFirstThunk);
        pAddress = (PVOID)(pjBase + pImport->FirstThunk);
        for (; pName->u1.AddressOfData; pName++, pAddress++)
        {
            if (IMAGE_SNAP_BY_ORDINAL(pName->u1.Ordinal))
                continue;
            pszFn = (PCSTR)((PIMAGE_IMPORT_BY_NAME)(pjBase + pName->u1.AddressOfData))->Name;
            pfn = !strcmp(pszFn, "GetProcAddress") ? (PROC)HostGetProcAddress : FindHostFn(pszFn);
            if (pfn && VirtualProtect(&pAddress->u1.Function, sizeof(PVOID), PAGE_READWRITE, &dwOld))
            {
                pAddress->u1.Function = (ULONG_PTR)pfn;
                VirtualProtect(&pAddress->u1.Function, sizeof(PVOID), dwOld, &dwOld);
            }
        }
    }
}

/** Does that for everything that came out of the driver's folder. */
static VOID
PatchDriver(PCWSTR pwszFolder)
{
    HMODULE ahModules[512];
    WCHAR wszFile[MAX_PATH];
    DWORD cb, i;
    size_t cch = wcslen(pwszFolder);

    if (!EnumProcessModules(GetCurrentProcess(), ahModules, sizeof(ahModules), &cb))
        return;
    for (i = 0; i < min(cb / sizeof(HMODULE), ARRAYSIZE(ahModules)); i++)
    {
        if (GetModuleFileNameW(ahModules[i], wszFile, MAX_PATH) && !_wcsnicmp(wszFile, pwszFolder, cch))
            PatchImports(ahModules[i]);
    }
}

static VOID CALLBACK
OnModuleLoaded(ULONG ulReason, const VOID *pData, PVOID pContext)
{
    if (ulReason == 1)
        PatchDriver(Host.wszFolder);
}

static BOOL
ReadDriverFile(HKEY hKey, PCWSTR pwszValue, PWSTR pwszPath)
{
    WCHAR wszFile[MAX_PATH];
    DWORD cb = sizeof(wszFile);

    if (RegQueryValueExW(hKey, pwszValue, NULL, NULL, (PBYTE)wszFile, &cb) != ERROR_SUCCESS || !*wszFile ||
        wcslen(Host.wszFolder) + wcslen(wszFile) >= MAX_PATH)
        return FALSE;
    wcscpy(pwszPath, Host.wszFolder);
    wcscat(pwszPath, wszFile);
    return TRUE;
}

/** Finds the files that the maker's setup left for this printer. */
static BOOL
FindDriver(VOID)
{
    DWORD cb = 0;
    PRINTER_INFO_2W *pInfo;
    WCHAR wszKey[MAX_PATH * 2];
    HKEY hKey;
    BOOL bOk;

    GetPrinterW(Host.hPrinter, 2, NULL, 0, &cb);
    pInfo = malloc(cb + 64);
    if (!pInfo || !GetPrinterW(Host.hPrinter, 2, (PBYTE)pInfo, cb, &cb))
        return FALSE;
    lstrcpynW(Host.wszName, pInfo->pDriverName, ARRAYSIZE(Host.wszName));
    free(pInfo);

    if (!GetPrinterDriverDirectoryW(NULL, ENVIRONMENT, 1, (PBYTE)Host.wszFolder, sizeof(Host.wszFolder) - 10, &cb))
        return FALSE;
    wcscat(Host.wszFolder, L"\\3\\");
    wcscpy(wszKey, L"SYSTEM\\CurrentControlSet\\Control\\Print\\Environments\\" ENVIRONMENT
                   L"\\Drivers\\Version-3\\");
    wcscat(wszKey, Host.wszName);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, wszKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return FALSE;
    bOk = ReadDriverFile(hKey, L"Driver", Host.wszDriver) &&
          ReadDriverFile(hKey, L"Configuration File", Host.wszConfig);
    ReadDriverFile(hKey, L"Data File", Host.wszData);
    RegCloseKey(hKey);
    return bOk;
}

static HMODULE
LoadPart(PCWSTR pwszFile)
{
    HMODULE hModule = LoadLibraryExW(pwszFile, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);

    if (!hModule)
        Say("%S doesn't load: %lu", pwszFile, GetLastError());
    PatchDriver(Host.wszFolder);
    return hModule;
}

static BOOL
LoadDriver(VOID)
{
    DRVENABLEDATA ded;
    BOOL (APIENTRY *pfnEnable)(ULONG, ULONG, DRVENABLEDATA*);
    LONG (NTAPI *pfnRegister)(ULONG, PVOID, PVOID, PVOID*);
    PVOID pvCookie;
    ULONG i;
    static const ULONG aulVersions[] = { 0x00030101, 0x00030100, 0x00030000 };

    if (!FindDriver())
    {
        Say("This printer has no driver from its maker");
        return FALSE;
    }
    /* The driver may load more of its files later */
    pfnRegister = (PVOID)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification");
    if (pfnRegister)
        pfnRegister(0, OnModuleLoaded, NULL, &pvCookie);

    Host.hConfig = LoadPart(Host.wszConfig);
    Host.hDriver = LoadPart(Host.wszDriver);
    if (!Host.hConfig || !Host.hDriver)
        return FALSE;
    Host.pfnPropertySheets = (PVOID)GetProcAddress(Host.hConfig, "DrvDocumentPropertySheets");
    Host.pfnCapabilities = (PVOID)GetProcAddress(Host.hConfig, "DrvDeviceCapabilities");

    pfnEnable = (PVOID)GetProcAddress(Host.hDriver, "DrvEnableDriver");
    if (!pfnEnable || !Host.pfnPropertySheets)
    {
        Say("%S isn't a printer driver", Host.wszDriver);
        return FALSE;
    }
    ZeroMemory(&ded, sizeof(ded));
    for (i = 0; i < ARRAYSIZE(aulVersions); i++)
        if (pfnEnable(aulVersions[i], sizeof(ded), &ded)) break;
    if (i == ARRAYSIZE(aulVersions))
    {
        Say("The driver doesn't want to start");
        return FALSE;
    }
    for (i = 0; i < ded.c; i++)
    {
        if (ded.pdrvfn[i].iFunc < INDEX_LAST)
            Host.apfn[ded.pdrvfn[i].iFunc] = ded.pdrvfn[i].pfn;
        Trace("has function %lu", ded.pdrvfn[i].iFunc);
    }
    return DRV(DrvEnablePDEV) && DRV(DrvCompletePDEV) && DRV(DrvEnableSurface);
}

PFN
DriverFn(ULONG iFunc)
{
    return Host.apfn[iFunc];
}

/** Lets the driver work out the page for these settings. */
static BOOL
EnablePdev(PDEVMODEW pdm)
{
    HSURF ahsurf[HS_DDI_MAX];

    ZeroMemory(ahsurf, sizeof(ahsurf));
    ZeroMemory(&Host.gdi, sizeof(Host.gdi));
    ZeroMemory(&Host.di, sizeof(Host.di));
    Host.dhpdev = DRV(DrvEnablePDEV)(pdm, Host.pwszPrinter, HS_DDI_MAX, ahsurf, sizeof(Host.gdi), (PVOID)&Host.gdi,
                                     sizeof(Host.di), &Host.di, (HDEV)&Host, Host.pwszPrinter,
                                     Host.hPrinter);
    if (!Host.dhpdev)
    {
        Say("The driver doesn't take the settings: %lu", GetLastError());
        return FALSE;
    }
    if (!Host.gdi.szlPhysSize.cx || !Host.gdi.szlPhysSize.cy)
    {
        Host.gdi.szlPhysSize.cx = Host.gdi.ulHorzRes;
        Host.gdi.szlPhysSize.cy = Host.gdi.ulVertRes;
        Host.gdi.ptlPhysOffset.x = Host.gdi.ptlPhysOffset.y = 0;
    }
    Trace("page %lu x %lu, %lu x %lu dpi, paper %ld x %ld, offset %ld,%ld, caps %lx, technology %lu, %lu bits",
          Host.gdi.ulHorzRes, Host.gdi.ulVertRes, Host.gdi.ulLogPixelsX, Host.gdi.ulLogPixelsY,
          Host.gdi.szlPhysSize.cx, Host.gdi.szlPhysSize.cy, Host.gdi.ptlPhysOffset.x, Host.gdi.ptlPhysOffset.y,
          Host.di.flGraphicsCaps, Host.gdi.ulTechnology, Host.gdi.cBitsPixel);
    DRV(DrvCompletePDEV)(Host.dhpdev, (HDEV)&Host);
    return TRUE;
}

static BOOL
EnableDevice(VOID)
{
    if (!EnablePdev(Host.pdm))
        return FALSE;
    Host.hsurf = DRV(DrvEnableSurface)(Host.dhpdev);
    if (!Host.hsurf)
    {
        Say("The driver gives no page to draw on: %lu", GetLastError());
        return FALSE;
    }
    Host.pso = HostLockSurface(Host.hsurf);
    if (!Host.pso->dhpdev) Host.pso->dhpdev = Host.dhpdev;
    Trace("surface %ld x %ld, type %u, format %lu, hooks %lx, banding %d", Host.pso->sizlBitmap.cx,
          Host.pso->sizlBitmap.cy, Host.pso->iType, Host.pso->iBitmapFormat, SurfOf(Host.pso)->flHooks,
          SurfOf(Host.pso)->bBanding);
    return TRUE;
}

/* PAGES *********************************************************************/

typedef struct _PAGE
{
    FILE *file;                     /* Where they come from, or */
    HANDLE hJob;                    /* the job in the queue */
    BYTE ajIn[65536];
    DWORD cbIn, ibIn;
    BYTE ajHead[1796];
    BOOL bHead;
    ULONG cx, cy, ulDpiX, ulDpiY, cjPixel;
    SURFOBJ *pso;                   /* 24 bits per pixel, blue first */
} PAGE;

static ULONG
GetBig(const BYTE *pj)
{
    return (pj[0] << 24) | (pj[1] << 16) | (pj[2] << 8) | pj[3];
}

static int
GetByte(PAGE *pPage)
{
    if (pPage->ibIn == pPage->cbIn)
    {
        pPage->ibIn = pPage->cbIn = 0;
        if (pPage->hJob)
        {
            if (!ReadPrinter(pPage->hJob, pPage->ajIn, sizeof(pPage->ajIn), &pPage->cbIn))
                pPage->cbIn = 0;
        }
        else
        {
            pPage->cbIn = (DWORD)fread(pPage->ajIn, 1, sizeof(pPage->ajIn), pPage->file);
        }
        if (!pPage->cbIn)
            return EOF;
    }
    return pPage->ajIn[pPage->ibIn++];
}

static BOOL
GetBytes(PAGE *pPage, PBYTE pj, ULONG cb)
{
    int ch;

    while (cb--)
    {
        if ((ch = GetByte(pPage)) == EOF) return FALSE;
        *pj++ = (BYTE)ch;
    }
    return TRUE;
}

/** Reads what the next page is like. */
static BOOL
ReadHead(PAGE *pPage)
{
    if (!pPage->bHead)
        pPage->bHead = GetBytes(pPage, pPage->ajHead, sizeof(pPage->ajHead));
    return pPage->bHead;
}

/** Reads the next page of the PWG Raster into a bitmap. */
static BOOL
ReadPage(PAGE *pPage)
{
    BYTE aj[4], *pjRow, *pjTo;
    ULONG x, y, cRows, c, i;
    int ch;
    SIZEL sizl;

    if (pPage->pso)
        HostDeleteSurface(pPage->pso->hsurf);
    pPage->pso = NULL;
    if (!ReadHead(pPage))
        return FALSE;
    pPage->bHead = FALSE;
    pPage->cx = GetBig(pPage->ajHead + 372);
    pPage->cy = GetBig(pPage->ajHead + 376);
    pPage->cjPixel = GetBig(pPage->ajHead + 388) / 8;
    if (!pPage->cx || !pPage->cy || pPage->cx > 60000 || pPage->cy > 60000 ||
        (pPage->cjPixel != 1 && pPage->cjPixel != 3))
    {
        Say("These pages can't be read");
        return FALSE;
    }

    sizl.cx = pPage->cx;
    sizl.cy = pPage->cy;
    pPage->pso = HostLockSurface((HSURF)HostCreateBitmap(sizl, 0, BMF_24BPP, BMF_TOPDOWN, NULL));
    if (!pPage->pso)
        return FALSE;
    for (y = 0; y < pPage->cy; y += cRows)
    {
        if ((ch = GetByte(pPage)) == EOF) return FALSE;
        cRows = min((ULONG)ch + 1, pPage->cy - y);
        pjRow = (PBYTE)pPage->pso->pvScan0 + (SSIZE_T)y * pPage->pso->lDelta;
        for (x = 0, pjTo = pjRow; x < pPage->cx; )
        {
            if ((ch = GetByte(pPage)) == EOF) return FALSE;
            c = ch < 128 ? ch + 1 : 257 - ch;
            if (c > pPage->cx - x) c = pPage->cx - x;
            for (i = 0; i < c; i++, pjTo += 3)
            {
                if (ch >= 128 || !i)
                    if (!GetBytes(pPage, aj, pPage->cjPixel)) return FALSE;
                pjTo[2] = aj[0];
                pjTo[1] = aj[pPage->cjPixel == 3 ? 1 : 0];
                pjTo[0] = aj[pPage->cjPixel == 3 ? 2 : 0];
            }
            x += c;
        }
        for (i = 1; i < cRows; i++)
            memcpy(pjRow + i * pPage->pso->lDelta, pjRow, pPage->cx * 3);
    }
    return TRUE;
}

/** Cuts out what the printer can reach, in the driver's dots. After that a plain copy is enough, which every driver
 *  can do. */
static BOOL
ScalePage(PAGE *pPage)
{
    SURFOBJ *pso;
    SIZEL sizl;
    RECTL rclDst, rclSrc;

    sizl.cx = Host.gdi.ulHorzRes;
    sizl.cy = Host.gdi.ulVertRes;
    pso = HostLockSurface((HSURF)HostCreateBitmap(sizl, 0, BMF_24BPP, BMF_TOPDOWN, NULL));
    if (!pso)
        return FALSE;
    memset(pso->pvBits, 0xFF, pso->cjBits);
    /* The whole sheet, the edges fall off by themselves */
    rclDst.left = -Host.gdi.ptlPhysOffset.x;
    rclDst.top = -Host.gdi.ptlPhysOffset.y;
    rclDst.right = rclDst.left + Host.gdi.szlPhysSize.cx;
    rclDst.bottom = rclDst.top + Host.gdi.szlPhysSize.cy;
    /* The same dots but for rounding: leave them alone, that keeps letters sharp */
    if (abs((int)(pPage->cx - Host.gdi.szlPhysSize.cx)) <= 4 && abs((int)(pPage->cy - Host.gdi.szlPhysSize.cy)) <= 4)
    {
        rclDst.right = rclDst.left + pPage->cx;
        rclDst.bottom = rclDst.top + pPage->cy;
    }
    rclSrc.left = rclSrc.top = 0;
    rclSrc.right = pPage->cx;
    rclSrc.bottom = pPage->cy;
    HostStretchBlt(pso, pPage->pso, NULL, NULL, &xloTrivial, NULL, NULL, &rclDst, &rclSrc, NULL, HALFTONE);
    HostDeleteSurface(pPage->pso->hsurf);
    pPage->pso = pso;
    return TRUE;
}

/** Shows the page to the driver, or the part of it from ptl on. Of that it takes what fits on its band. */
static BOOL
DrawPage(PAGE *pPage, POINTL ptl)
{
    HOSTCLIP Clip;
    RECTL rclDst;
    ULONG flHooks = SurfOf(Host.pso)->flHooks;
    BOOL bRet;

    rclDst.left = rclDst.top = 0;
    rclDst.right = min((LONG)Host.gdi.ulHorzRes - ptl.x, Host.pso->sizlBitmap.cx);
    rclDst.bottom = min((LONG)Host.gdi.ulVertRes - ptl.y, Host.pso->sizlBitmap.cy);
    if (ptl.x < 0 || ptl.y < 0 || rclDst.right <= 0 || rclDst.bottom <= 0)
        return TRUE;
    HostInitClip(&Clip, &rclDst);

    if ((flHooks & HOOK_COPYBITS) && DRV(DrvCopyBits))
        bRet = DRV(DrvCopyBits)(Host.pso, pPage->pso, &Clip.co, &xloTrivial, &rclDst, &ptl);
    else if ((flHooks & HOOK_BITBLT) && DRV(DrvBitBlt))
        bRet = DRV(DrvBitBlt)(Host.pso, pPage->pso, NULL, &Clip.co, &xloTrivial, &rclDst, &ptl, NULL, NULL, NULL,
                              0xCCCC);
    else
        bRet = HostCopyBits(Host.pso, pPage->pso, &Clip.co, &xloTrivial, &rclDst, &ptl);
    Trace("From %ld,%ld on: %d", ptl.x, ptl.y, bRet);
    return bRet;
}

static BOOL
PrintJob(PAGE *pPage)
{
    BOOL bOk = TRUE;
    POINTL ptl;
    ULONG cPages = 0;

    if (DRV(DrvStartDoc) && !DRV(DrvStartDoc)(Host.pso, Host.pwszJob, Host.dwJob))
    {
        Say("The driver doesn't start the document: %lu", GetLastError());
        return FALSE;
    }
    while (bOk && ReadPage(pPage))
    {
        if (DRV(DrvStartPage) && !DRV(DrvStartPage)(Host.pso))
        {
            Say("The driver doesn't start the page: %lu", GetLastError());
            bOk = FALSE;
            break;
        }
        ptl.x = ptl.y = 0;
        bOk = ScalePage(pPage);
        if (!bOk)
        {
            /* Not enough memory */
        }
        else if (SurfOf(Host.pso)->bBanding)
        {
            bOk = DRV(DrvStartBanding)(Host.pso, &ptl);
            while (bOk && ptl.x != -1)
            {
                bOk = DrawPage(pPage, ptl) && DRV(DrvNextBand)(Host.pso, &ptl);
            }
        }
        else
        {
            bOk = DrawPage(pPage, ptl) && (!DRV(DrvSendPage) || DRV(DrvSendPage)(Host.pso));
        }
        if (!bOk) Say("Page %lu failed: %lu", cPages + 1, GetLastError());
        cPages++;
    }
    if (DRV(DrvEndDoc) && !DRV(DrvEndDoc)(Host.pso, bOk ? 0 : ED_ABORTDOC))
        bOk = FALSE;
    Trace("%lu pages, %I64u bytes", cPages, Host.cbOut);
    return bOk && cPages;
}

/* SETTINGS ******************************************************************/

static PDEVMODEW
AllocSettings(VOID)
{
    LONG cb = HostDocumentProperties(NULL, NULL, NULL, NULL, NULL, 0);
    PDEVMODEW pdm = cb > 0 ? calloc(1, cb + 64) : NULL;

    if (!pdm)
        Say("The driver has no settings: %ld, %lu", cb, GetLastError());
    return pdm;
}

/** What the user chose in the maker's own window, or the maker's own choice. */
static PDEVMODEW
GetSettings(VOID)
{
    PDEVMODEW pdm, pdmKept;
    DWORD cb = 0, dwType;

    pdm = AllocSettings();
    if (!pdm)
        return NULL;
    if (GetPrinterDataW(Host.hPrinter, PAWPRINT_MAKER_VALUE, &dwType, NULL, 0, &cb) == ERROR_MORE_DATA &&
        cb >= FIELD_OFFSET(DEVMODEW, dmFields) && (pdmKept = calloc(1, cb)))
    {
        if (GetPrinterDataW(Host.hPrinter, PAWPRINT_MAKER_VALUE, &dwType, (PBYTE)pdmKept, cb, &cb) == ERROR_SUCCESS &&
            (DWORD)pdmKept->dmSize + pdmKept->dmDriverExtra <= cb &&
            HostDocumentProperties(NULL, NULL, NULL, pdm, pdmKept, DM_IN_BUFFER | DM_OUT_BUFFER) == IDOK)
        {
            free(pdmKept);
            return pdm;
        }
        free(pdmKept);
    }
    if (HostDocumentProperties(NULL, NULL, NULL, pdm, NULL, DM_OUT_BUFFER) < 0)
    {
        Say("The driver doesn't tell its settings: %lu", GetLastError());
        free(pdm);
        return NULL;
    }
    return pdm;
}

/** Has the driver look over changed settings, so that its private part fits again. */
static BOOL
MergeSettings(PDEVMODEW *ppdm)
{
    PDEVMODEW pdm = AllocSettings();

    if (!pdm)
        return FALSE;
    if (HostDocumentProperties(NULL, NULL, NULL, pdm, *ppdm, DM_IN_BUFFER | DM_OUT_BUFFER) < 0)
    {
        free(pdm);
        return FALSE;
    }
    free(*ppdm);
    *ppdm = pdm;
    return TRUE;
}

typedef struct _PAPERS
{
    LONG c;
    WORD *pw;
    POINT *ppt;                     /* 1/10 mm */
    WCHAR (*pwsz)[64];
} PAPERS;

static BOOL
GetPapers(PDEVMODEW pdm, PAPERS *p)
{
    p->c = (LONG)HostDeviceCapabilities(NULL, NULL, DC_PAPERS, NULL, pdm);
    if (p->c <= 0 || p->c > 1000)
        return FALSE;
    p->pw = calloc(p->c + 1, sizeof(WORD));
    p->ppt = calloc(p->c + 1, sizeof(POINT));
    p->pwsz = calloc(p->c + 1, sizeof(*p->pwsz));
    return p->pw && p->ppt && p->pwsz &&
           (LONG)HostDeviceCapabilities(NULL, NULL, DC_PAPERS, (PWSTR)p->pw, pdm) == p->c &&
           (LONG)HostDeviceCapabilities(NULL, NULL, DC_PAPERSIZE, (PWSTR)p->ppt, pdm) == p->c &&
           (LONG)HostDeviceCapabilities(NULL, NULL, DC_PAPERNAMES, (PWSTR)p->pwsz, pdm) == p->c;
}

static VOID
ChoosePaper(PDEVMODEW pdm, const PAPERS *p, LONG i)
{
    pdm->dmPaperSize = p->pw[i];
    pdm->dmPaperWidth = (short)p->ppt[i].x;
    pdm->dmPaperLength = (short)p->ppt[i].y;
    pdm->dmFields = (pdm->dmFields & ~(DM_PAPERWIDTH | DM_PAPERLENGTH | DM_FORMNAME)) | DM_PAPERSIZE;
}

/** Takes over what the user chose in the program: paper, color, copies, both sides. */
static BOOL
ApplyJob(const BYTE *pjHead)
{
    PAPERS Papers;
    LONG i, iBest = -1, dBest = 40, d;
    LONG cx = MulDiv(GetBig(pjHead + 352), 254, 72), cy = MulDiv(GetBig(pjHead + 356), 254, 72);

    if (GetPapers(Host.pdm, &Papers))
    {
        /* The one that is set already wins if several have this size, like plain and without edges */
        for (i = 0; i < Papers.c; i++)
        {
            d = abs((int)(Papers.ppt[i].x - cx)) + abs((int)(Papers.ppt[i].y - cy));
            if (Papers.pw[i] == (WORD)Host.pdm->dmPaperSize) d--;
            if (d < dBest)
            {
                dBest = d;
                iBest = i;
            }
        }
        if (iBest >= 0)
            ChoosePaper(Host.pdm, &Papers, iBest);
        else
            Say("The driver doesn't know paper of %ld x %ld", cx, cy);
    }
    Host.pdm->dmOrientation = DMORIENT_PORTRAIT;        /* The pages come upright already */
    Host.pdm->dmCopies = (short)max(GetBig(pjHead + 340), 1);
    Host.pdm->dmCollate = GetBig(pjHead + 264) ? DMCOLLATE_TRUE : DMCOLLATE_FALSE;
    Host.pdm->dmDuplex = !GetBig(pjHead + 272) ? DMDUP_SIMPLEX :
                         GetBig(pjHead + 368) ? DMDUP_HORIZONTAL : DMDUP_VERTICAL;
    Host.pdm->dmColor = GetBig(pjHead + 420) >= 3 ? DMCOLOR_COLOR : DMCOLOR_MONOCHROME;
    Host.pdm->dmFields |= DM_ORIENTATION | DM_COPIES | DM_COLLATE | DM_COLOR | DM_DUPLEX;
    return MergeSettings(&Host.pdm);
}

/** Asks the driver what the printer can do and keeps the answer where PawOS's own settings look for it. */
static int
StoreCaps(VOID)
{
    PAPERS Papers;
    PPAWPRINT_CAPS pCaps;
    PPAWPRINT_MEDIA pMedia;
    PDEVMODEW pdm;
    LONG i;
    DWORD cb, dwError, dw;

    pdm = AllocSettings();
    if (!Host.pdm || !pdm || !GetPapers(Host.pdm, &Papers))
        return 1;
    cb = FIELD_OFFSET(PAWPRINT_CAPS, aMedia) + Papers.c * sizeof(PAWPRINT_MEDIA);
    pCaps = calloc(1, cb + sizeof(PAWPRINT_CAPS));
    if (!pCaps)
        return 1;
    pCaps->ulVersion = PAWPRINT_CAPS_VERSION;
    if (HostDeviceCapabilities(NULL, NULL, DC_COLORDEVICE, NULL, Host.pdm) == 1) pCaps->ulFlags |= PAWPRINT_CAP_COLOR;
    if (HostDeviceCapabilities(NULL, NULL, DC_DUPLEX, NULL, Host.pdm) == 1) pCaps->ulFlags |= PAWPRINT_CAP_DUPLEX;
    dw = HostDeviceCapabilities(NULL, NULL, DC_COPIES, NULL, Host.pdm);
    pCaps->ulMaxCopies = (LONG)dw > 1 ? min(dw, 999) : 1;
    if (pCaps->ulMaxCopies > 1) pCaps->ulFlags |= PAWPRINT_CAP_COPIES;

    for (i = 0; i < Papers.c; i++)
    {
        /* Not the one where the user types in the size */
        if (Papers.ppt[i].x < 200 || Papers.ppt[i].y < 200 || Papers.pw[i] == DMPAPER_USER)
            continue;
        ChoosePaper(Host.pdm, &Papers, i);
        Host.pdm->dmOrientation = DMORIENT_PORTRAIT;
        if (HostDocumentProperties(NULL, NULL, NULL, pdm, Host.pdm, DM_IN_BUFFER | DM_OUT_BUFFER) < 0 ||
            !EnablePdev(pdm))
            continue;
        if (Host.gdi.ulLogPixelsX && Host.gdi.ulLogPixelsY)
        {
            pMedia = &pCaps->aMedia[pCaps->cMedia];
            pMedia->ulWidth = Papers.ppt[i].x * 10;
            pMedia->ulHeight = Papers.ppt[i].y * 10;
#define HMM(dots, dpi) ((dots) > 0 ? MulDiv(dots, 2540, dpi) : 0)
            pMedia->ulMarginLeft = HMM(Host.gdi.ptlPhysOffset.x, Host.gdi.ulLogPixelsX);
            pMedia->ulMarginTop = HMM(Host.gdi.ptlPhysOffset.y, Host.gdi.ulLogPixelsY);
            pMedia->ulMarginRight = HMM(Host.gdi.szlPhysSize.cx - Host.gdi.ptlPhysOffset.x - (LONG)Host.gdi.ulHorzRes,
                                        Host.gdi.ulLogPixelsX);
            pMedia->ulMarginBottom = HMM(Host.gdi.szlPhysSize.cy - Host.gdi.ptlPhysOffset.y -
                                         (LONG)Host.gdi.ulVertRes, Host.gdi.ulLogPixelsY);
#undef HMM
            pMedia->lPaper = Papers.pw[i];
            lstrcpynW(pMedia->szName, Papers.pwsz[i], ARRAYSIZE(pMedia->szName));
            if (Papers.pw[i] == (WORD)pdm->dmPaperSize && i == 0) pCaps->iDefaultMedia = 0;
            pCaps->ulDpi = max(pCaps->ulDpi, min(Host.gdi.ulLogPixelsX, 600));
            Trace("%S: %lu x %lu, edges %lu %lu %lu %lu", pMedia->szName, pMedia->ulWidth, pMedia->ulHeight,
                  pMedia->ulMarginLeft, pMedia->ulMarginTop, pMedia->ulMarginRight, pMedia->ulMarginBottom);
            pCaps->cMedia++;
        }
        if (DRV(DrvDisablePDEV)) DRV(DrvDisablePDEV)(Host.dhpdev);
        Host.dhpdev = NULL;
    }
    if (!pCaps->cMedia)
        return 1;

    /* What the maker suggests is what the user sees first */
    if (HostDocumentProperties(NULL, NULL, NULL, pdm, NULL, DM_OUT_BUFFER) >= 0)
        for (dw = 0; dw < pCaps->cMedia; dw++)
            if (pCaps->aMedia[dw].lPaper == (WORD)pdm->dmPaperSize) pCaps->iDefaultMedia = dw;

    cb = FIELD_OFFSET(PAWPRINT_CAPS, aMedia) + pCaps->cMedia * sizeof(PAWPRINT_MEDIA);
    dwError = SetPrinterDataW(Host.hPrinter, PAWPRINT_CAPS_VALUE, REG_BINARY, (PBYTE)pCaps, max(cb, sizeof(*pCaps)));
    Trace("%lu papers, %lu dpi, flags %lx, up to %lu copies, stored: %lu", pCaps->cMedia, pCaps->ulDpi, pCaps->ulFlags,
          pCaps->ulMaxCopies, dwError);
    return dwError != ERROR_SUCCESS;
}

/** Paper, color and so on also show in PawOS's own settings, which count for each document. Keep them alike. */
static VOID
TellPrinter(const DEVMODEW *pdmMaker)
{
    DEVMODEW dmIn;
    PRINTER_INFO_8W Info;
    LONG cb = DocumentPropertiesW(NULL, Host.hPrinter, Host.pwszPrinter, NULL, NULL, 0);

    Info.pDevMode = cb > 0 ? calloc(1, cb) : NULL;
    if (!Info.pDevMode)
        return;

    ZeroMemory(&dmIn, sizeof(dmIn));
    CopyMemory(&dmIn, pdmMaker, min(pdmMaker->dmSize, sizeof(dmIn)));
    dmIn.dmSize = sizeof(dmIn);
    dmIn.dmDriverExtra = 0;
    dmIn.dmFields &= DM_PAPERSIZE | DM_ORIENTATION | DM_COLOR | DM_DUPLEX | DM_COPIES;
    if (DocumentPropertiesW(NULL, Host.hPrinter, Host.pwszPrinter, Info.pDevMode, &dmIn,
                            DM_IN_BUFFER | DM_OUT_BUFFER) == IDOK)
        SetPrinterW(Host.hPrinter, 8, (PBYTE)&Info, 0);
    free(Info.pDevMode);
}

/** The window that the maker made. What the user chooses there counts for every job from then on. */
static int
ShowSettings(HWND hwnd)
{
    LONG (WINAPI *pfnShow)(HWND, PVOID, LPARAM, LPDWORD);
    DOCUMENTPROPERTYHEADER dph;
    PDEVMODEW pdm = AllocSettings();
    DWORD dwResult = 0;
    LONG lResult;

    pfnShow = (PVOID)GetProcAddress(LoadLibraryW(L"compstui.dll"), "CommonPropertySheetUIW");
    if (!pdm || !Host.pdm || !pfnShow)
        return 1;
    ZeroMemory(&dph, sizeof(dph));
    dph.cbSize = sizeof(dph);
    dph.hPrinter = Host.hPrinter;
    dph.pszPrinterName = Host.pwszPrinter;
    dph.pdmIn = Host.pdm;
    dph.pdmOut = pdm;
    dph.cbOut = Host.pdm->dmSize + Host.pdm->dmDriverExtra;
    dph.fMode = DM_IN_BUFFER | DM_IN_PROMPT | DM_OUT_BUFFER;
    lResult = pfnShow(hwnd, (PVOID)Host.pfnPropertySheets, (LPARAM)&dph, &dwResult);
    Trace("The window ended with %ld, %lu", lResult, dwResult);
    if (lResult < 0)
        return 1;
    if (dwResult != CPSUI_OK || !pdm->dmSize)
        return MAKER_SAME;
    if (SetPrinterDataW(Host.hPrinter, PAWPRINT_MAKER_VALUE, REG_BINARY, (PBYTE)pdm,
                        pdm->dmSize + pdm->dmDriverExtra) != ERROR_SUCCESS)
        return 1;
    TellPrinter(pdm);
    return 0;
}

/* MAIN **********************************************************************/

static int
PrintPages(PCWSTR pwszPages)
{
    static PAGE Page;
    BYTE aj[4];
    WCHAR wszJob[MAX_PATH + 32];

    if (!wcscmp(pwszPages, L"job:"))
    {
        _snwprintf(wszJob, ARRAYSIZE(wszJob) - 1, L"%s, Job %lu", Host.pwszPrinter, Host.dwJob);
        if (!OpenPrinterW(wszJob, &Page.hJob, NULL))
        {
            Say("Job %lu can't be opened: %lu", Host.dwJob, GetLastError());
            return 1;
        }
    }
    else
    {
        Page.file = _wfopen(pwszPages, L"rb");
    }
    if ((!Page.hJob && !Page.file) || !GetBytes(&Page, aj, 4) || memcmp(aj, "RaS2", 4) || !ReadHead(&Page))
    {
        Say("There are no pages in it");
        return 1;
    }
    _setmode(_fileno(stdout), _O_BINARY);
    Host.out = stdout;
    if (!Host.pdm || !ApplyJob(Page.ajHead) || !EnableDevice() || !PrintJob(&Page))
        return 1;
    if (DRV(DrvDisableSurface)) DRV(DrvDisableSurface)(Host.dhpdev);
    if (DRV(DrvDisablePDEV)) DRV(DrvDisablePDEV)(Host.dhpdev);
    return fflush(Host.out) != 0;
}

static PCWSTR
FindArgument(int argc, wchar_t **argv, PCWSTR pwszName)
{
    int i;
    SIZE_T cch = wcslen(pwszName);

    for (i = 3; i < argc; i++)
    {
        if (!wcsncmp(argv[i], pwszName, cch))
            return argv[i] + cch;
    }
    return NULL;
}

/** A new printer is found in two ways, by the spooler and as a device. One after the other, or it would be there twice. */
static VOID
WaitForOthers(VOID)
{
    HANDLE hMutex = CreateMutexW(NULL, FALSE, L"Global\\PawOSMakerPrinterSetup");

    /* It is released when this program ends */
    if (hMutex)
        WaitForSingleObject(hMutex, 120000);
}

int
wmain(int argc, wchar_t **argv)
{
    int iResult = 2;

    if (argc > 1 && !wcscmp(argv[1], L"-v"))
    {
        bVerbose = TRUE;
        argv++;
        argc--;
    }
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc > 1 && (!wcscmp(argv[1], L"attach") || !wcscmp(argv[1], L"install")))
        WaitForOthers();
    if (argc > 1 && !wcscmp(argv[1], L"attach"))
        return AttachPrinters(argc > 2 ? argv[2] : NULL);
    if (argc < 3)
        return 2;
    if (!wcscmp(argv[1], L"install"))
    {
        return InstallFromInf(argv[2], FindArgument(argc, argv, L"model="), FindArgument(argc, argv, L"id="),
                              FindArgument(argc, argv, L"port="), FindArgument(argc, argv, L"name="));
    }

    Host.pwszPrinter = argv[2];
    Host.dwJob = argc > 4 ? _wtoi(argv[4]) : 1;
    Host.pwszJob = argc > 5 ? argv[5] : L"Document";
    if (!OpenPrinterW(Host.pwszPrinter, &Host.hPrinter, NULL))
    {
        Say("There is no printer called %S", Host.pwszPrinter);
        return 1;
    }
    if (!LoadDriver())
        iResult = 1;
    else
    {
        Host.pdm = GetSettings();
        if (!wcscmp(argv[1], L"caps"))
            iResult = StoreCaps();
        else if (!wcscmp(argv[1], L"settings"))
            iResult = ShowSettings(argc > 3 ? (HWND)(ULONG_PTR)_wcstoui64(argv[3], NULL, 0) : NULL);
        else if (!wcscmp(argv[1], L"print") && argc > 3)
            iResult = PrintPages(argv[3]);
    }

    /* Drivers leave threads behind, which nobody has to wait for */
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), iResult);
    return iResult;
}
