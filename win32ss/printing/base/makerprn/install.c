/*
 * PROJECT:     PawOS print system
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Installs the printer driver of a printer's maker
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * A maker's setup program leaves the work to Windows: "here is my INF file, install it for this printer". This does it.
 * It copies what the INF lists, tells the spooler about the driver, and gives it the printer if that is connected.
 */

#include "makerprn.h"
#include "install.h"
#include <setupapi.h>

#define KEY_PRINT       L"SYSTEM\\CurrentControlSet\\Control\\Print\\"
#define KEY_DRIVERS     KEY_PRINT L"Environments\\" ENVIRONMENT L"\\Drivers\\Version-3"
/* Where ippmon keeps the printers it has seen */
#define KEY_PORTS       KEY_PRINT L"Monitors\\PawOS Network Printers\\Ports"
#define IPPMON_NO_DRIVER    L"none"

/* The folders an INF for printers may name */
#define PRNDIR_DRIVER    66000
#define PRNDIR_PROCESSOR 66001
#define PRNDIR_SYSTEM    66002
#define PRNDIR_COLOR     66003
#define PRNDIR_WEB       66004

#define MAX_IDS         1024
#define MAX_FILES       32768

typedef struct _MODEL
{
    WCHAR wszName[MAX_PATH];
    WCHAR wszSection[LINE_LEN];
    WCHAR wszzIds[MAX_IDS];         /* The hardware IDs, one after the other */
} MODEL;

/* WHICH PRINTER IS IT *******************************************************/

/** A piece of the name that a printer has for itself: "MFG:Canon;MDL:TS3300 series;..." */
static BOOL
GetIdField(PCWSTR pwszId, PCWSTR pwszShort, PCWSTR pwszLong, PWSTR pwsz, SIZE_T cch)
{
    SIZE_T i, cchName;
    PCWSTR p = pwszId, pName;

    while (p && *p)
    {
        while (*p == L' ' || *p == L';')
            p++;
        for (i = 0; i < 2; i++)
        {
            pName = i ? pwszLong : pwszShort;
            cchName = wcslen(pName);
            if (!_wcsnicmp(p, pName, cchName) && p[cchName] == L':')
            {
                for (p += cchName + 1; *p == L' '; p++);
                for (i = 0; i + 1 < cch && p[i] && p[i] != L';'; i++)
                    pwsz[i] = p[i];
                while (i && pwsz[i - 1] == L' ')
                    i--;
                pwsz[i] = 0;
                return i != 0;
            }
        }
        p = wcschr(p, L';');
    }
    pwsz[0] = 0;
    return FALSE;
}

static VOID
Underline(PWSTR pwsz)
{
    for (; *pwsz; pwsz++)
    {
        if (*pwsz <= L' ' || *pwsz == L',')
            *pwsz = L'_';
    }
}

/** The same as in usbprint.sys: a CRC-16, except for one number in its table. */
static USHORT
Checksum(PCWSTR pwsz)
{
    /* Two halves of a byte at a time. The last number of ausHigh should be 0x4400. In Windows it isn't, so the names of
       all printers in the world come from the wrong one */
    static const USHORT ausLow[16] = {
        0x0000, 0xC0C1, 0xC181, 0x0140, 0xC301, 0x03C0, 0x0280, 0xC241, 0xC601, 0x06C0, 0x0780, 0xC741, 0x0500, 0xC5C1, 0xC481, 0x0440 };
    static const USHORT ausHigh[16] = {
        0x0000, 0xCC01, 0xD801, 0x1400, 0xF001, 0x3C00, 0x2800, 0xE401, 0xA001, 0x6C00, 0x7800, 0xB401, 0x5000, 0x9C01, 0x8801, 0x4600 };
    BYTE bByte;
    USHORT us = 0;

    for (; *pwsz; pwsz++)
    {
        bByte = (BYTE)(*pwsz ^ us);
        us = (us >> 8) ^ ausLow[bByte & 15] ^ ausHigh[bByte >> 4];
    }
    return us;
}

/**
 * Whether a hardware ID of an INF means the printer that calls itself pwszId.
 * Windows builds such IDs from the maker and the model: the first 20 letters and a checksum, or the whole without one.
 * The checksum tells apart models that have the first 20 letters in common, as all LaserJets of HP do.
 */
static BOOL
IsPrinter(PCWSTR pwszHardwareId, PCWSTR pwszId)
{
    WCHAR wszMaker[128], wszModel[256], wszName[400], wszCommand[128];
    PCWSTR p = wcsrchr(pwszHardwareId, L'\\');
    PWSTR pEnd;
    SIZE_T cch;
    USHORT usSum;

    if (!wcsncmp(pwszHardwareId, L"WSDPRINT", 8))
        return FALSE;
    p = p ? p + 1 : pwszHardwareId;

    if (GetIdField(pwszId, L"CID", L"COMPATIBLE ID", wszCommand, ARRAYSIZE(wszCommand)))
    {
        Underline(wszCommand);
        if (!_wcsnicmp(p, L"1284_CID_", 9) && !_wcsicmp(p + 9, wszCommand))
            return TRUE;
    }

    if (!GetIdField(pwszId, L"MFG", L"MANUFACTURER", wszMaker, ARRAYSIZE(wszMaker)) ||
        !GetIdField(pwszId, L"MDL", L"MODEL", wszModel, ARRAYSIZE(wszModel)))
        return FALSE;
    wcscpy(wszName, wszMaker);
    wcscat(wszName, wszModel);
    usSum = Checksum(wszName);
    Underline(wszName);
    if (!_wcsicmp(p, wszName))
        return TRUE;

    cch = min(wcslen(wszName), 20);
    if (wcslen(p) != cch + 4 || _wcsnicmp(p, wszName, cch))
        return FALSE;
    return wcstoul(p + cch, &pEnd, 16) == usSum && !*pEnd;
}

static BOOL
IsPrinterAny(PCWSTR pwszzIds, PCWSTR pwszId)
{
    for (; *pwszzIds; pwszzIds += wcslen(pwszzIds) + 1)
    {
        if (IsPrinter(pwszzIds, pwszId))
            return TRUE;
    }
    return FALSE;
}

/** The n-th port of ippmon: where it leads, and the name the printer has for itself. */
static BOOL
GetPort(DWORD i, PWSTR pwszPort, DWORD cchPort, PWSTR pwszId, DWORD cchId, PBOOL pbCable)
{
    BOOL bOk;
    DWORD cb = (cchId - 1) * sizeof(WCHAR);
    HKEY hKey, hPort;
    WCHAR wszHost[128] = L"";

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KEY_PORTS, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return FALSE;
    bOk = RegEnumKeyExW(hKey, i, pwszPort, &cchPort, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
    ZeroMemory(pwszId, cchId * sizeof(WCHAR));
    if (bOk && RegOpenKeyExW(hKey, pwszPort, 0, KEY_READ, &hPort) == ERROR_SUCCESS)
    {
        RegQueryValueExW(hPort, L"ID", NULL, NULL, (PBYTE)pwszId, &cb);
        cb = sizeof(wszHost) - sizeof(WCHAR);
        RegQueryValueExW(hPort, L"Host", NULL, NULL, (PBYTE)wszHost, &cb);
        RegCloseKey(hPort);
    }
    RegCloseKey(hKey);
    /* The others speak IPP, which no maker's driver does */
    *pbCable = !wcscmp(wszHost, L"usb") && pwszId[0];
    return bOk;
}

static BOOL
FindCablePort(PCWSTR pwszzIds, PWSTR pwszPort, DWORD cchPort)
{
    BOOL bCable;
    DWORD i;
    WCHAR wszId[512];

    for (i = 0; GetPort(i, pwszPort, cchPort, wszId, ARRAYSIZE(wszId), &bCable); i++)
    {
        if (bCable && IsPrinterAny(pwszzIds, wszId))
            return TRUE;
    }
    return FALSE;
}

/** Newer printers have two ports, one of them for IPP. */
static BOOL
IsSamePrinter(PCWSTR pwszPort, PCWSTR pwszOther)
{
    BOOL bCable;
    DWORD i;
    WCHAR wszId[512], wszFirst[512] = L"", wszSecond[512] = L"", wszPort[64];

    if (!_wcsicmp(pwszPort, pwszOther))
        return TRUE;
    for (i = 0; GetPort(i, wszPort, ARRAYSIZE(wszPort), wszId, ARRAYSIZE(wszId), &bCable); i++)
    {
        if (!_wcsicmp(wszPort, pwszPort))
            wcscpy(wszFirst, wszId);
        else if (!_wcsicmp(wszPort, pwszOther))
            wcscpy(wszSecond, wszId);
    }
    return wszFirst[0] && !wcscmp(wszFirst, wszSecond);
}

static BOOL
PortExists(PCWSTR pwszPort)
{
    BOOL bFound = FALSE;
    DWORD c = 0, cb = 0, i;
    PORT_INFO_1W *pInfo;

    EnumPortsW(NULL, 1, NULL, 0, &cb, &c);
    pInfo = malloc(cb + 1024);
    if (!pInfo || !EnumPortsW(NULL, 1, (PBYTE)pInfo, cb + 1024, &cb, &c))
        c = 0;
    for (i = 0; i < c && !bFound; i++)
        bFound = !_wcsicmp(pInfo[i].pName, pwszPort);
    free(pInfo);
    return bFound;
}

/* THE INF *******************************************************************/

/** How well a decoration like NTamd64.6.1 fits, 0 if not at all. PawOS runs what was made for any 64-bit Windows. */
static ULONG
RateDecoration(PCWSTR pwsz)
{
    ULONG ulMajor = 0, ulMinor = 0;

    if (_wcsnicmp(pwsz, L"NTamd64", 7) || (pwsz[7] && pwsz[7] != L'.'))
        return 0;
    if (pwsz[7])
    {
        ulMajor = wcstoul(pwsz + 8, (PWSTR*)&pwsz, 10);
        if (*pwsz == L'.')
            ulMinor = wcstoul(pwsz + 1, NULL, 10);
    }
    return 1 + min(ulMajor, 0xFFF) * 0x1000 + min(ulMinor, 0xFFF);
}

/** The section with the models of a maker, for our kind of processor. */
static BOOL
GetModelsSection(PINFCONTEXT pMaker, PWSTR pwszSection)
{
    DWORD i;
    ULONG ulBest = 0, ulRate;
    WCHAR wszBest[LINE_LEN] = L"", wszDecoration[LINE_LEN];

    if (!SetupGetStringFieldW(pMaker, 1, pwszSection, LINE_LEN, NULL))
        return FALSE;
    for (i = 2; SetupGetStringFieldW(pMaker, i, wszDecoration, ARRAYSIZE(wszDecoration), NULL); i++)
    {
        ulRate = RateDecoration(wszDecoration);
        if (ulRate > ulBest)
        {
            ulBest = ulRate;
            wcscpy(wszBest, wszDecoration);
        }
    }
    if (!ulBest || wcslen(pwszSection) + wcslen(wszBest) + 2 > LINE_LEN)
        return FALSE;
    wcscat(pwszSection, L".");
    wcscat(pwszSection, wszBest);
    return TRUE;
}

/**
 * Calls for every model that the INF knows. Ends early when the callback returns FALSE.
 * An INF without anything for 64-bit programs has no model for us.
 */
static VOID
EnumModels(HINF hInf, BOOL (*pfn)(const MODEL*, PVOID), PVOID pContext)
{
    BOOL bGoOn = TRUE;
    DWORD i;
    INFCONTEXT Line, Maker;
    MODEL Model;
    PWSTR p;
    WCHAR wszSection[LINE_LEN];

    if (!SetupFindFirstLineW(hInf, L"Manufacturer", NULL, &Maker))
        return;
    do
    {
        if (!GetModelsSection(&Maker, wszSection) || !SetupFindFirstLineW(hInf, wszSection, NULL, &Line))
            continue;
        do
        {
            ZeroMemory(&Model, sizeof(Model));
            if (!SetupGetStringFieldW(&Line, 0, Model.wszName, ARRAYSIZE(Model.wszName), NULL) ||
                !SetupGetStringFieldW(&Line, 1, Model.wszSection, ARRAYSIZE(Model.wszSection), NULL))
                continue;
            p = Model.wszzIds;
            for (i = 2; p + 2 < Model.wszzIds + MAX_IDS &&
                        SetupGetStringFieldW(&Line, i, p, (DWORD)(Model.wszzIds + MAX_IDS - 1 - p), NULL); i++)
            {
                if (*p)
                    p += wcslen(p) + 1;
            }
            *p = 0;
            bGoOn = pfn(&Model, pContext);
        }
        while (bGoOn && SetupFindNextLine(&Line, &Line));
    }
    while (bGoOn && SetupFindNextLine(&Maker, &Maker));
}

typedef struct _WANTED
{
    PCWSTR pwszName, pwszHardwareId;
    MODEL *pModel;
    WCHAR wszPort[64], wszLast[MAX_PATH];
    ULONG cModels;
    ULONG ulFound;      /* 0 nothing, 1 the first one in the file, 2 what was asked for, or what's on the cable */
} WANTED;

static BOOL
PickModel(const MODEL *pModel, PVOID pContext)
{
    PCWSTR p;
    WANTED *pWanted = pContext;
    WCHAR wszPort[64];

    /* A model has one line for the cable and one for the network */
    if (!pWanted->cModels || _wcsicmp(pModel->wszName, pWanted->wszLast))
        pWanted->cModels++;
    wcscpy(pWanted->wszLast, pModel->wszName);
    if (pWanted->pwszName && _wcsicmp(pModel->wszName, pWanted->pwszName))
        return TRUE;
    if (pWanted->pwszHardwareId)
    {
        for (p = pModel->wszzIds; *p && _wcsicmp(p, pWanted->pwszHardwareId); p += wcslen(p) + 1);
        if (!*p)
            return TRUE;
    }

    if (FindCablePort(pModel->wszzIds, wszPort, ARRAYSIZE(wszPort)))
        wcscpy(pWanted->wszPort, wszPort);
    else if (pWanted->ulFound)
        return TRUE;
    pWanted->ulFound = (pWanted->pwszName || pWanted->pwszHardwareId || pWanted->wszPort[0]) ? 2 : 1;
    *pWanted->pModel = *pModel;
    return !pWanted->wszPort[0];
}

static UINT CALLBACK
OnFile(PVOID pContext, UINT uMessage, UINT_PTR u1, UINT_PTR u2)
{
    ULONG *pcMissing = pContext;
    PFILEPATHS_W pPaths = (PFILEPATHS_W)u1;
    PSOURCE_MEDIA_W pMedia = (PSOURCE_MEDIA_W)u1;

    switch (uMessage)
    {
        case SPFILENOTIFY_NEEDMEDIA:
            /* Everything has to lie beside the INF, nobody has disks anymore */
            wcscpy((PWSTR)u2, pMedia->SourcePath);
            return FILEOP_DOIT;

        case SPFILENOTIFY_COPYERROR:
            Say("%S can't be copied to %S, error %u", pPaths->Source, pPaths->Target, pPaths->Win32Error);
            (*pcMissing)++;
            return FILEOP_SKIP;

        case SPFILENOTIFY_STARTCOPY:
        case SPFILENOTIFY_STARTDELETE:
        case SPFILENOTIFY_STARTRENAME:
            return FILEOP_DOIT;

        case SPFILENOTIFY_DELETEERROR:
        case SPFILENOTIFY_RENAMEERROR:
            return FILEOP_SKIP;

        case SPFILENOTIFY_TARGETNEWER:
            return FALSE;

        case SPFILENOTIFY_TARGETEXISTS:
        case SPFILENOTIFY_LANGMISMATCH:
            return TRUE;
    }
    return TRUE;
}

/** Puts the files of the INF where it says, the ones for the driver's folder into ours. */
static BOOL
CopyDriverFiles(HINF hInf, PCWSTR pwszSection, PCWSTR pwszDataSection, PCWSTR pwszSource, PCWSTR pwszFolder)
{
    BOOL bOk;
    DWORD cb;
    HSPFILEQ hQueue;
    ULONG cMissing = 0;
    WCHAR wsz[MAX_PATH];

    SetupSetDirectoryIdW(hInf, PRNDIR_DRIVER, pwszFolder);
    if (GetPrintProcessorDirectoryW(NULL, ENVIRONMENT, 1, (PBYTE)wsz, sizeof(wsz), &cb))
        SetupSetDirectoryIdW(hInf, PRNDIR_PROCESSOR, wsz);
    GetSystemDirectoryW(wsz, ARRAYSIZE(wsz) - 40);
    SetupSetDirectoryIdW(hInf, PRNDIR_SYSTEM, wsz);
    wcscat(wsz, L"\\spool\\drivers\\color");
    SetupSetDirectoryIdW(hInf, PRNDIR_COLOR, wsz);
    /* Pages for a web server that nobody has */
    SetupSetDirectoryIdW(hInf, PRNDIR_WEB, pwszFolder);

    hQueue = SetupOpenFileQueue();
    if (hQueue == INVALID_HANDLE_VALUE)
        return FALSE;
    bOk = SetupInstallFilesFromInfSectionW(hInf, NULL, hQueue, pwszSection, pwszSource, SP_COPY_NEWER_OR_SAME);
    if (bOk && pwszDataSection[0])
        SetupInstallFilesFromInfSectionW(hInf, NULL, hQueue, pwszDataSection, pwszSource, SP_COPY_NEWER_OR_SAME);
    if (!bOk)
        Say("The list of files in %S can't be read, error %lu", pwszSection, GetLastError());
    else if (!SetupCommitFileQueueW(NULL, hQueue, OnFile, &cMissing))
        Say("Copying ended with error %lu", GetLastError());
    Trace("The files are copied, %lu missing", cMissing);
    SetupCloseFileQueue(hQueue);
    return bOk;
}

/** Collects the full names of all files in a folder, and in the ones below. */
static VOID
CollectFiles(PCWSTR pwszFolder, PWSTR pwszzFiles, SIZE_T *pcch, BOOL bDelete)
{
    HANDLE hFind;
    WCHAR wszPath[MAX_PATH];
    WIN32_FIND_DATAW Data;

    if (wcslen(pwszFolder) + 3 > MAX_PATH)
        return;
    wcscpy(wszPath, pwszFolder);
    wcscat(wszPath, L"\\*");
    hFind = FindFirstFileW(wszPath, &Data);
    if (hFind == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (!wcscmp(Data.cFileName, L".") || !wcscmp(Data.cFileName, L"..") ||
            wcslen(pwszFolder) + wcslen(Data.cFileName) + 2 > MAX_PATH)
            continue;
        wcscpy(wszPath, pwszFolder);
        wcscat(wszPath, L"\\");
        wcscat(wszPath, Data.cFileName);
        if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            CollectFiles(wszPath, pwszzFiles, pcch, bDelete);
        }
        else if (bDelete)
        {
            SetFileAttributesW(wszPath, FILE_ATTRIBUTE_NORMAL);
            DeleteFileW(wszPath);
        }
        else if (*pcch + wcslen(wszPath) + 2 < MAX_FILES)
        {
            wcscpy(pwszzFiles + *pcch, wszPath);
            *pcch += wcslen(wszPath) + 1;
            pwszzFiles[*pcch] = 0;
        }
    }
    while (FindNextFileW(hFind, &Data));
    FindClose(hFind);
    if (bDelete)
        RemoveDirectoryW(pwszFolder);
}

static PCWSTR
FindFile(PCWSTR pwszzFiles, PCWSTR pwszName)
{
    PCWSTR p;

    for (p = pwszzFiles; *p; p += wcslen(p) + 1)
    {
        if (!_wcsicmp(wcsrchr(p, L'\\') + 1, pwszName))
            return p;
    }
    return NULL;
}

/** One of the lines that name the parts of the driver. It may also be in the section with the data. */
static BOOL
GetPart(HINF hInf, PCWSTR pwszSection, PCWSTR pwszDataSection, PCWSTR pwszKey, PWSTR pwsz)
{
    pwsz[0] = 0;
    return SetupGetLineTextW(NULL, hInf, pwszSection, pwszKey, pwsz, MAX_PATH, NULL) ||
           (pwszDataSection[0] && SetupGetLineTextW(NULL, hInf, pwszDataSection, pwszKey, pwsz, MAX_PATH, NULL));
}

/** So that the printer gets this driver when it is plugged in some day. */
static VOID
KeepIds(const MODEL *pModel)
{
    PCWSTR p = pModel->wszzIds;
    HKEY hKey;
    WCHAR wszKey[MAX_PATH * 2] = KEY_DRIVERS L"\\";

    while (*p)
        p += wcslen(p) + 1;
    wcscat(wszKey, pModel->wszName);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, wszKey, 0, KEY_WRITE, &hKey) != ERROR_SUCCESS)
        return;
    RegSetValueExW(hKey, L"PawPrinterIds", 0, REG_MULTI_SZ, (PBYTE)pModel->wszzIds, (DWORD)(p + 1 - pModel->wszzIds) * sizeof(WCHAR));
    RegCloseKey(hKey);
}

static int
InstallDriver(HINF hInf, PCWSTR pwszInf, const MODEL *pModel)
{
    BOOL bOk;
    DRIVER_INFO_3W Driver;
    int iResult = MAKER_FAILED;
    PCWSTR pDriver, pConfig, pData, pHelp;
    PWSTR pwszzFiles;
    SIZE_T cch = 0;
    WCHAR wszSection[LINE_LEN], wszDataSection[LINE_LEN], wszSource[MAX_PATH], wszFolder[MAX_PATH];
    WCHAR wszDriver[MAX_PATH], wszConfig[MAX_PATH], wszData[MAX_PATH], wszHelp[MAX_PATH];

    if (!SetupDiGetActualSectionToInstallW(hInf, pModel->wszSection, wszSection, ARRAYSIZE(wszSection), NULL, NULL))
        lstrcpynW(wszSection, pModel->wszSection, ARRAYSIZE(wszSection));
    if (!SetupGetLineTextW(NULL, hInf, wszSection, L"DataSection", wszDataSection, ARRAYSIZE(wszDataSection), NULL))
        wszDataSection[0] = 0;

    /* What isn't said has the name of the section */
    if (!GetPart(hInf, wszSection, wszDataSection, L"DriverFile", wszDriver))
        wcscpy(wszDriver, pModel->wszSection);
    if (!GetPart(hInf, wszSection, wszDataSection, L"DataFile", wszData))
        wcscpy(wszData, pModel->wszSection);
    if (!GetPart(hInf, wszSection, wszDataSection, L"ConfigFile", wszConfig))
        wcscpy(wszConfig, wszDriver);
    GetPart(hInf, wszSection, wszDataSection, L"HelpFile", wszHelp);
    Say("%S: section %S, driver %S, settings %S, data %S", pModel->wszName, wszSection, wszDriver, wszConfig, wszData);

    wcscpy(wszSource, pwszInf);
    *wcsrchr(wszSource, L'\\') = 0;
    if (!GetTempPathW(ARRAYSIZE(wszFolder) - 30, wszFolder))
        return MAKER_FAILED;
    _snwprintf(wszFolder + wcslen(wszFolder), 28, L"PawPrint%lu", GetCurrentProcessId());
    CreateDirectoryW(wszFolder, NULL);

    pwszzFiles = calloc(MAX_FILES, sizeof(WCHAR));
    if (pwszzFiles && CopyDriverFiles(hInf, wszSection, wszDataSection, wszSource, wszFolder))
    {
        CollectFiles(wszFolder, pwszzFiles, &cch, FALSE);
        Trace("%lu letters of file names in %S", (ULONG)cch, wszFolder);
        pDriver = FindFile(pwszzFiles, wszDriver);
        pConfig = FindFile(pwszzFiles, wszConfig);
        pData = FindFile(pwszzFiles, wszData);
        pHelp = wszHelp[0] ? FindFile(pwszzFiles, wszHelp) : NULL;
        if (!pDriver || !pConfig)
        {
            /* Most often UNIDRV.DLL or PSCRIPT5.DLL. Those are Microsoft's, and only Windows has them */
            Say("%S isn't among the files", pDriver ? wszConfig : wszDriver);
            iResult = MAKER_NEEDS_WINDOWS;
        }
        else
        {
            ZeroMemory(&Driver, sizeof(Driver));
            Driver.cVersion = 3;
            Driver.pName = (PWSTR)pModel->wszName;
            Driver.pEnvironment = ENVIRONMENT;
            Driver.pDriverPath = (PWSTR)pDriver;
            Driver.pDataFile = (PWSTR)(pData ? pData : pDriver);
            Driver.pConfigFile = (PWSTR)pConfig;
            Driver.pHelpFile = (PWSTR)pHelp;
            Driver.pDependentFiles = pwszzFiles;
            Driver.pDefaultDataType = L"RAW";
            bOk = AddPrinterDriverExW(NULL, 3, (PBYTE)&Driver, APD_COPY_ALL_FILES | APD_COPY_FROM_DIRECTORY);
            if (bOk)
            {
                KeepIds(pModel);
                iResult = MAKER_OK;
            }
            else
            {
                Say("The spooler doesn't take the driver, error %lu", GetLastError());
            }
        }
    }
    CollectFiles(wszFolder, NULL, NULL, TRUE);
    free(pwszzFiles);
    return iResult;
}

/* THE PRINTER ***************************************************************/

/** PawOS's own printer on this port makes room. TRUE if there already is one with the driver. */
static BOOL
MakeRoom(PCWSTR pwszPort, PCWSTR pwszDriver, PBOOL pbDefault)
{
    BOOL bThere = FALSE;
    DWORD c = 0, cb = 0, cch, i;
    HANDLE hPrinter;
    PRINTER_DEFAULTSW Defaults = { NULL, NULL, PRINTER_ALL_ACCESS };
    PRINTER_INFO_2W *pInfo;
    WCHAR wszDefault[MAX_PATH];

    *pbDefault = FALSE;
    cch = ARRAYSIZE(wszDefault);
    if (!GetDefaultPrinterW(wszDefault, &cch))
        wszDefault[0] = 0;

    EnumPrintersW(PRINTER_ENUM_LOCAL, NULL, 2, NULL, 0, &cb, &c);
    pInfo = malloc(cb + 1024);
    if (!pInfo || !EnumPrintersW(PRINTER_ENUM_LOCAL, NULL, 2, (PBYTE)pInfo, cb + 1024, &cb, &c))
        c = 0;
    for (i = 0; i < c; i++)
    {
        if (!IsSamePrinter(pwszPort, pInfo[i].pPortName))
            continue;
        if (!_wcsicmp(pInfo[i].pDriverName, pwszDriver))
        {
            Say("%S has this driver already", pInfo[i].pPrinterName);
            bThere = TRUE;
        }
        else if (!_wcsicmp(pInfo[i].pDriverName, PAWPRINT_DRIVER_NAME) && OpenPrinterW(pInfo[i].pPrinterName, &hPrinter, &Defaults))
        {
            Say("%S makes room for the maker's driver", pInfo[i].pPrinterName);
            if (!_wcsicmp(pInfo[i].pPrinterName, wszDefault))
                *pbDefault = TRUE;
            DeletePrinter(hPrinter);
            ClosePrinter(hPrinter);
        }
    }
    free(pInfo);
    return bThere;
}

int
AddMakerPrinter(PCWSTR pwszDriver, PCWSTR pwszPort, PCWSTR pwszName)
{
    BOOL bDefault;
    DWORD i;
    HANDLE hPrinter = NULL;
    PRINTER_INFO_2W Info;
    WCHAR wszName[MAX_PATH];

    if (MakeRoom(pwszPort, pwszDriver, &bDefault))
        return MAKER_OK;

    ZeroMemory(&Info, sizeof(Info));
    Info.pPrinterName = wszName;
    Info.pPortName = (PWSTR)pwszPort;
    Info.pDriverName = (PWSTR)pwszDriver;
    Info.pPrintProcessor = L"winprint";
    Info.pDatatype = L"RAW";
    Info.Attributes = PRINTER_ATTRIBUTE_LOCAL | PRINTER_ATTRIBUTE_DO_COMPLETE_FIRST;
    for (i = 1; i < 100 && !hPrinter; i++)
    {
        if (i == 1)
            _snwprintf(wszName, ARRAYSIZE(wszName) - 1, L"%s", pwszName);
        else
            _snwprintf(wszName, ARRAYSIZE(wszName) - 1, L"%s (%lu)", pwszName, i);
        wszName[ARRAYSIZE(wszName) - 1] = 0;
        hPrinter = AddPrinterW(NULL, 2, (PBYTE)&Info);
        if (!hPrinter && GetLastError() != ERROR_PRINTER_ALREADY_EXISTS)
            break;
    }
    if (!hPrinter)
    {
        Say("The printer can't be added, error %lu", GetLastError());
        return MAKER_FAILED;
    }
    ClosePrinter(hPrinter);
    Say("New printer \"%S\" at %S", wszName, pwszPort);
    if (bDefault)
        SetDefaultPrinterW(wszName);
    return MAKER_OK;
}

/** An INF that setupapi has put into the Inf folder as oemN.inf: its files are next to the copy in the driver store. */
static VOID
FindInStore(PWSTR pwszInf)
{
    HANDLE hFind;
    UINT cch;
    WCHAR wszPath[MAX_PATH * 3], wszDir[MAX_PATH], wszOem[32];
    WIN32_FIND_DATAW Find;

    cch = GetWindowsDirectoryW(wszPath, MAX_PATH);
    if (!cch || cch >= MAX_PATH)
        return;
    wcscat(wszPath, L"\\inf\\oem");
    cch = wcslen(wszPath);
    if (_wcsnicmp(pwszInf, wszPath, cch) || wcslen(&pwszInf[cch - 3]) >= ARRAYSIZE(wszOem))
        return;
    wcscpy(wszOem, &pwszInf[cch - 3]);
    if (wcschr(wszOem, L'.'))
        *wcschr(wszOem, L'.') = 0;

    GetSystemDirectoryW(wszDir, ARRAYSIZE(wszDir));
    _snwprintf(wszPath, ARRAYSIZE(wszPath) - 1, L"%s\\DriverStore\\FileRepository\\*_%s", wszDir, wszOem);
    hFind = FindFirstFileW(wszPath, &Find);
    if (hFind == INVALID_HANDLE_VALUE)
        return;
    FindClose(hFind);
    *wcsrchr(wszPath, L'\\') = 0;
    _snwprintf(&wszPath[wcslen(wszPath)], MAX_PATH, L"\\%s\\", Find.cFileName);
    cch = wcslen(wszPath);
    wcscpy(&wszPath[cch], L"*.inf");
    hFind = FindFirstFileW(wszPath, &Find);
    if (hFind == INVALID_HANDLE_VALUE)
        return;
    FindClose(hFind);
    if (cch + wcslen(Find.cFileName) < MAX_PATH)
    {
        wcscpy(&wszPath[cch], Find.cFileName);
        wcscpy(pwszInf, wszPath);
    }
}

/**
 * Puts a driver from elsewhere into the driver store, as Windows does. That unpacks its cabinets all at once, and the
 * driver is still there when the download is long gone. pwszOem gets the name that it has in the Inf folder.
 */
static BOOL
PutIntoStore(PWSTR pwszInf, PWSTR pwszOem)
{
    PWSTR pwszName;
    WCHAR wszDir[MAX_PATH], wszNew[MAX_PATH];

    pwszOem[0] = 0;
    GetSystemDirectoryW(wszDir, ARRAYSIZE(wszDir) - 20);
    wcscat(wszDir, L"\\DriverStore\\");
    if (!_wcsnicmp(pwszInf, wszDir, wcslen(wszDir)))
        return TRUE;

    wcscpy(wszDir, pwszInf);
    *wcsrchr(wszDir, L'\\') = 0;
    if (!SetupCopyOEMInfW(pwszInf, wszDir, SPOST_PATH, 0, wszNew, ARRAYSIZE(wszNew), NULL, &pwszName))
    {
        Say("%S doesn't get into the driver store, error %lu", pwszInf, GetLastError());
        return FALSE;
    }
    wcscpy(pwszOem, pwszName);
    wcscpy(pwszInf, wszNew);
    FindInStore(pwszInf);
    return TRUE;
}

/**
 * Installs the driver from an INF. Without a model it takes the one on the cable, or the only one.
 * @param pwszPort where the printer is. Without one it is looked for on the cable, with "-" only the driver is installed
 */
int
InstallFromInf(PCWSTR pwszInf, PCWSTR pwszModel, PCWSTR pwszHardwareId, PCWSTR pwszPort, PCWSTR pwszName)
{
    HINF hInf;
    int iResult;
    MODEL Model;
    WANTED Wanted;
    WCHAR wszInf[MAX_PATH], wszOem[MAX_PATH], wszStored[MAX_PATH];

    if (!GetFullPathNameW(pwszInf, ARRAYSIZE(wszInf), wszInf, NULL))
        return MAKER_FAILED;
    FindInStore(wszInf);
    hInf = SetupOpenInfFileW(wszInf, L"Printer", INF_STYLE_WIN4, NULL);
    if (hInf == INVALID_HANDLE_VALUE)
    {
        Say("%S isn't a printer's INF, error %lu", wszInf, GetLastError());
        return MAKER_FAILED;
    }

    ZeroMemory(&Wanted, sizeof(Wanted));
    Wanted.pwszName = pwszModel;
    Wanted.pwszHardwareId = pwszHardwareId;
    Wanted.pModel = &Model;
    EnumModels(hInf, PickModel, &Wanted);
    if (!Wanted.ulFound || (Wanted.ulFound == 1 && Wanted.cModels > 1))
    {
        Say("None of the %lu models in %S is the wanted one", Wanted.cModels, wszInf);
        SetupCloseInfFile(hInf);
        return Wanted.cModels ? MAKER_NOT_CONNECTED : MAKER_NEEDS_WINDOWS;
    }

    wcscpy(wszStored, wszInf);
    iResult = InstallDriver(hInf, PutIntoStore(wszStored, wszOem) ? wszStored : wszInf, &Model);
    SetupCloseInfFile(hInf);
    if (iResult != MAKER_OK && wszOem[0])
        SetupUninstallOEMInfW(wszOem, SUOI_FORCEDELETE, NULL);
    Say("Driver %S: %d, its printer is at \"%S\"", Model.wszName, iResult, Wanted.wszPort);
    if (iResult != MAKER_OK || (pwszPort && !wcscmp(pwszPort, L"-")))
        return iResult;
    /* Setup programs may ask for a port that Windows would have, such as USB001 */
    if (!pwszPort || !PortExists(pwszPort))
        pwszPort = Wanted.wszPort;
    if (!pwszPort[0])
        return MAKER_NOT_CONNECTED;
    return AddMakerPrinter(Model.wszName, pwszPort, pwszName ? pwszName : Model.wszName);
}

typedef struct _PRINTER_ASKED
{
    PCWSTR pwszId;
    BOOL bFound;
} PRINTER_ASKED;

static BOOL
IsForPrinter(const MODEL *pModel, PVOID pContext)
{
    PRINTER_ASKED *pAsked = pContext;

    pAsked->bFound = IsPrinterAny(pModel->wszzIds, pAsked->pwszId);
    return !pAsked->bFound;
}

/** Setup programs may have left a driver for a printer that wasn't there yet: setupapi keeps those in the driver store. */
static int
InstallFromStore(PCWSTR pwszId, PCWSTR pwszPort)
{
    HANDLE hDir, hFile;
    HINF hInf;
    int iResult = MAKER_NOT_CONNECTED;
    PRINTER_ASKED Asked;
    WCHAR wszStore[MAX_PATH], wszPath[MAX_PATH * 3];
    WIN32_FIND_DATAW Dir, File;

    if (!GetSystemDirectoryW(wszStore, ARRAYSIZE(wszStore) - 40))
        return MAKER_FAILED;
    wcscat(wszStore, L"\\DriverStore\\FileRepository\\");
    wcscpy(wszPath, wszStore);
    wcscat(wszPath, L"*");
    hDir = FindFirstFileW(wszPath, &Dir);
    if (hDir == INVALID_HANDLE_VALUE)
        return MAKER_NOT_CONNECTED;
    do
    {
        if (Dir.cFileName[0] == L'.' || !(Dir.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        _snwprintf(wszPath, ARRAYSIZE(wszPath) - 1, L"%s%s\\*.inf", wszStore, Dir.cFileName);
        hFile = FindFirstFileW(wszPath, &File);
        if (hFile == INVALID_HANDLE_VALUE)
            continue;
        do
        {
            _snwprintf(wszPath, ARRAYSIZE(wszPath) - 1, L"%s%s\\%s", wszStore, Dir.cFileName, File.cFileName);
            hInf = SetupOpenInfFileW(wszPath, L"Printer", INF_STYLE_WIN4, NULL);
            if (hInf == INVALID_HANDLE_VALUE)
                continue;
            Asked.pwszId = pwszId;
            Asked.bFound = FALSE;
            EnumModels(hInf, IsForPrinter, &Asked);
            SetupCloseInfFile(hInf);
            if (Asked.bFound)
                iResult = InstallFromInf(wszPath, NULL, NULL, pwszPort, NULL);
        }
        while (iResult != MAKER_OK && FindNextFileW(hFile, &File));
        FindClose(hFile);
    }
    while (iResult != MAKER_OK && FindNextFileW(hDir, &Dir));
    FindClose(hDir);
    return iResult;
}

/** Gives every printer on the cable the driver of its maker, if one is installed and the printer doesn't have it yet. */
int
AttachPrinters(PCWSTR pwszOnlyPort)
{
    BOOL bCable;
    DWORD cb, cch, i, j;
    HKEY hKey, hDriver;
    int iResult = MAKER_NOT_CONNECTED;
    WCHAR wszDriver[MAX_PATH], wszId[512], wszPort[64], wszzIds[MAX_IDS + 1];

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KEY_DRIVERS, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return MAKER_FAILED;
    for (i = 0; GetPort(i, wszPort, ARRAYSIZE(wszPort), wszId, ARRAYSIZE(wszId), &bCable); i++)
    {
        if (!bCable || (pwszOnlyPort && _wcsicmp(pwszOnlyPort, wszPort)))
            continue;
        for (j = 0; cch = ARRAYSIZE(wszDriver),
                    RegEnumKeyExW(hKey, j, wszDriver, &cch, NULL, NULL, NULL, NULL) == ERROR_SUCCESS; j++)
        {
            ZeroMemory(wszzIds, sizeof(wszzIds));
            cb = MAX_IDS * sizeof(WCHAR);
            if (RegOpenKeyExW(hKey, wszDriver, 0, KEY_READ, &hDriver) != ERROR_SUCCESS)
                continue;
            RegQueryValueExW(hDriver, L"PawPrinterIds", NULL, NULL, (PBYTE)wszzIds, &cb);
            RegCloseKey(hDriver);
            if (IsPrinterAny(wszzIds, wszId))
            {
                iResult = AddMakerPrinter(wszDriver, wszPort, wszDriver);
                cch = MAXDWORD;
                break;
            }
        }
        if (cch != MAXDWORD)
            iResult = InstallFromStore(wszId, wszPort);
    }
    RegCloseKey(hKey);
    return iResult;
}
