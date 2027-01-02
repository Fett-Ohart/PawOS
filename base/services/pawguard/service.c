/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The checker: answers the driver, and talks to the window
 *
 * It must not load any DLL after it has signed up with the driver on behalf of others:
 * it isn't asked about its own, but everybody else waits for it.
 */

#include "pawguard.h"

#define WORKERS         8       /* some of them wait for ClamAV, and the others go on */
#define MAX_ALERTS      32

static WCHAR ServiceName[] = L"PawGuard";
static SERVICE_STATUS_HANDLE hStatus;
static SERVICE_STATUS ServiceStatus;
static HANDLE hStopEvent;

static CRITICAL_SECTION AlertLock;
static PAWGUARD_ITEM Alerts[MAX_ALERTS];
static ULONG AlertCount;
static BYTE LastHash[PG_HASH_SIZE];
static DWORD LastTick;

static CRITICAL_SECTION SwitchLock;
static HANDLE hWorkers[WORKERS];
static volatile LONG Enabled;

/* ALERTS *********************************************************************/

/* Locks a bad file up and puts it on the list for the window */
VOID
PgHandleBadFile(PCWSTR NtPath, const PG_FINDING *Finding)
{
    PAWGUARD_ITEM Item;
    BOOL bRepeat;

    /* Windows tries some programs several times in a row. One alert is enough. */
    EnterCriticalSection(&AlertLock);
    bRepeat = !memcmp(LastHash, Finding->Hash, PG_HASH_SIZE) && GetTickCount() - LastTick < 10000;
    CopyMemory(LastHash, Finding->Hash, PG_HASH_SIZE);
    LastTick = GetTickCount();
    LeaveCriticalSection(&AlertLock);

    if (!PgLockUp(NtPath, Finding, &Item) && bRepeat)
        return;

    EnterCriticalSection(&AlertLock);
    if (AlertCount == MAX_ALERTS)
    {
        MoveMemory(Alerts, Alerts + 1, sizeof(Alerts) - sizeof(Alerts[0]));
        AlertCount--;
    }
    Alerts[AlertCount++] = Item;
    LeaveCriticalSection(&AlertLock);
}

typedef struct _BAD_FILE
{
    PG_FINDING Finding;
    WCHAR Path[PAWGUARD_MAX_PATH];
    BOOL bLate;                     /* it was let in before we had an answer */
} BAD_FILE, *PBAD_FILE;

static
DWORD
WINAPI
BadFileThread(PVOID Parameter)
{
    PBAD_FILE Bad = Parameter;

    if (Bad->bLate)
        PgLateBad(Bad->Path, &Bad->Finding);
    else
        PgHandleBadFile(Bad->Path, &Bad->Finding);
    HeapFree(GetProcessHeap(), 0, Bad);
    return 0;
}

/* THE DOOR *******************************************************************/

static
DWORD
WINAPI
WorkerThread(PVOID Parameter)
{
    PAWGUARD_REQUEST Request;
    PAWGUARD_ANSWER Answer;
    PG_SOURCE Source = { NULL };
    PG_FINDING Finding;
    HANDLE hDevice, hThread;
    PBAD_FILE Bad;
    BOOL bLate;
    DWORD cb;

    /* Each worker needs a handle of its own, calls on one handle wait for each other */
    hDevice = CreateFileW(PAWGUARD_WIN32_NAME, GENERIC_READ | GENERIC_WRITE,
                          FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hDevice == INVALID_HANDLE_VALUE)
        return GetLastError();

    while (Enabled)
    {
        if (!DeviceIoControl(hDevice, IOCTL_PAWGUARD_WAIT, NULL, 0, &Request, sizeof(Request), &cb, NULL))
            break;
        if (cb != sizeof(Request))
            continue;       /* a second without work */

        Source.hFile = NULL;
        Source.hDevice = hDevice;
        Source.Id = Request.Id;
        Request.Path[PAWGUARD_MAX_PATH - 1] = 0;
        Source.Path = Request.Path;
        Source.ProcessId = Request.ProcessId;
        Answer.Id = Request.Id;
        /* A driver is only compared, others wait for it. drivers.c has the engines look at it. */
        Answer.Verdict = PgScan(&Source, !Request.Driver && !PgIsEngine(Request.ProcessId), &Finding);
        if (Request.Driver && Answer.Verdict == PAWGUARD_VERDICT_CLEAN && !PgDriverMayLoad(Finding.Hash, Request.Path))
            Answer.Verdict = PAWGUARD_VERDICT_UNKNOWN;
        Answer.Status = Finding.Status;
        /* This fails when the driver didn't want to wait any longer */
        bLate = !DeviceIoControl(hDevice, IOCTL_PAWGUARD_ANSWER, &Answer, sizeof(Answer), NULL, 0, &cb, NULL);

        if (Finding.bDoubt)
            PgDoubt(Request.Path, &Finding);
        if (bLate && !Request.Driver && Answer.Verdict != PAWGUARD_VERDICT_BAD && !PgIsEngine(Request.ProcessId))
            PgLookLater(Request.Path, NULL);

        /* Not here: the file is only free once the program got its answer, and others wait */
        if (Answer.Verdict == PAWGUARD_VERDICT_BAD &&
            (Bad = HeapAlloc(GetProcessHeap(), 0, sizeof(*Bad))) != NULL)
        {
            Bad->Finding = Finding;
            Bad->bLate = bLate;
            StringCchCopyW(Bad->Path, _countof(Bad->Path), Request.Path);
            hThread = CreateThread(NULL, 0, BadFileThread, Bad, 0, NULL);
            if (hThread)
                CloseHandle(hThread);
            else
                HeapFree(GetProcessHeap(), 0, Bad);
        }
    }
    CloseHandle(hDevice);
    return 0;
}

static
VOID
SwitchGuard(BOOL bOn, BOOL bTakeDrivers)
{
    ULONG i;

    EnterCriticalSection(&SwitchLock);
    if (bOn && !Enabled)
    {
        if (bTakeDrivers)
            PgTakeLoadedDrivers();
        Enabled = TRUE;
        for (i = 0; i < WORKERS; i++)
            hWorkers[i] = CreateThread(NULL, 0, WorkerThread, NULL, 0, NULL);
        PgWatchDocuments(TRUE);
    }
    else if (!bOn && Enabled)
    {
        /* When the last worker closes its handle, the driver lets everybody through */
        Enabled = FALSE;
        PgWatchDocuments(FALSE);
        for (i = 0; i < WORKERS; i++)
        {
            if (!hWorkers[i])
                continue;
            WaitForSingleObject(hWorkers[i], 10000);
            CloseHandle(hWorkers[i]);
            hWorkers[i] = NULL;
        }
    }
    LeaveCriticalSection(&SwitchLock);
}

DWORD
PgReadValue(PCWSTR Name, DWORD dwDefault)
{
    DWORD dwValue = dwDefault, cb = sizeof(dwValue), dwType;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, PG_KEY, 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(hKey, Name, NULL, &dwType, (PBYTE)&dwValue, &cb) != ERROR_SUCCESS ||
            dwType != REG_DWORD)
        {
            dwValue = dwDefault;
        }
        RegCloseKey(hKey);
    }
    return dwValue;
}

DWORD
PgWriteValue(PCWSTR Name, DWORD dwValue)
{
    LONG lError;
    HKEY hKey;

    lError = RegCreateKeyExW(HKEY_LOCAL_MACHINE, PG_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL);
    if (lError == ERROR_SUCCESS)
    {
        lError = RegSetValueExW(hKey, Name, 0, REG_DWORD, (PBYTE)&dwValue, sizeof(dwValue));
        RegCloseKey(hKey);
    }
    return lError;
}

/* The whole list takes 1.1 GB. With less than 6 GB, "Use less memory" is on until somebody
   says otherwise. A bit is taken off, because the firmware and graphics keep some for themselves. */
static
DWORD
IsSmallPc(VOID)
{
    MEMORYSTATUSEX Memory = { sizeof(Memory) };

    return GlobalMemoryStatusEx(&Memory) && Memory.ullTotalPhys < (ULONGLONG)5500 * 1024 * 1024;
}

/* THE WINDOW *****************************************************************/

static
DWORD
CheckFile(PCWSTR Path, PULONG pBad)
{
    WCHAR szNtPath[PAWGUARD_MAX_PATH + 4];
    PG_SOURCE Source = { NULL };
    PG_FINDING Finding;
    ULONG Verdict;
    HANDLE hFile;

    if (FAILED(StringCchPrintfW(szNtPath, _countof(szNtPath), L"\\??\\%s", Path)))
        return ERROR_FILENAME_EXCED_RANGE;
    hFile = PgOpenNtPath(szNtPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN);
    if (hFile == INVALID_HANDLE_VALUE)
        return GetLastError();
    Source.hFile = hFile;
    Source.Path = szNtPath;
    Source.bThorough = TRUE;
    Verdict = PgScan(&Source, TRUE, &Finding);
    CloseHandle(hFile);

    *pBad = Verdict == PAWGUARD_VERDICT_BAD;
    if (*pBad)
        PgHandleBadFile(szNtPath, &Finding);
    else if (Finding.bDoubt)
        PgDoubt(szNtPath, &Finding);
    return Verdict == PAWGUARD_VERDICT_UNREADABLE || Verdict == PAWGUARD_VERDICT_LOCKED ? ERROR_READ_FAULT : ERROR_SUCCESS;
}

static
VOID
GetCounts(PPAWGUARD_COUNTS Counts)
{
    HANDLE hDevice;
    DWORD cb;

    hDevice = CreateFileW(PAWGUARD_WIN32_NAME, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                          NULL, OPEN_EXISTING, 0, NULL);
    if (hDevice != INVALID_HANDLE_VALUE)
    {
        DeviceIoControl(hDevice, IOCTL_PAWGUARD_GET_COUNTS, NULL, 0, Counts, sizeof(*Counts), &cb, NULL);
        CloseHandle(hDevice);
    }
}

static
VOID
AnswerCall(PPAWGUARD_CALL Call, PPAWGUARD_REPLY Reply)
{
    BOOL bLoading;

    Call->Path[PAWGUARD_MAX_PATH - 1] = 0;
    switch (Call->Command)
    {
        case PawGuardStatus:
            Reply->Status.Enabled = Enabled;
            Reply->Status.Known = PgKnownCount() + PgEngineRules();
            Reply->Status.LessMemory = PgReadValue(L"LessMemory", IsSmallPc());
            Reply->Status.Memory = PgEngineMemory(&bLoading);
            Reply->Status.Loading = bLoading;
            Reply->Status.ListMissing = PgListMissing();
            Reply->Status.DriverCheck = PgDriverCheckOn();
            GetCounts(&Reply->Status.Counts);
            PgDogStatus(Reply);
            break;

        case PawGuardSetEnabled:
            SwitchGuard(Call->Value != 0, TRUE);
            Reply->Error = PgWriteValue(L"Enabled", Call->Value != 0);
            break;

        case PawGuardSetLessMemory:
            PgSetLessMemory(Call->Value != 0);
            Reply->Error = PgWriteValue(L"LessMemory", Call->Value != 0);
            break;

        case PawGuardNextAlert:
            EnterCriticalSection(&AlertLock);
            if (AlertCount)
            {
                Reply->Item = Alerts[0];
                MoveMemory(Alerts, Alerts + 1, --AlertCount * sizeof(Alerts[0]));
            }
            else
            {
                Reply->Error = ERROR_NO_MORE_ITEMS;
            }
            LeaveCriticalSection(&AlertLock);
            break;

        case PawGuardGetLocked:
            Reply->Error = PgGetLocked(Call->Value, &Reply->Item);
            break;

        case PawGuardGiveBack:
            Reply->Error = PgGiveBack(Call->Id);
            break;

        case PawGuardDelete:
            Reply->Error = PgDeleteLocked(Call->Id);
            break;

        case PawGuardCheckFile:
            Reply->Error = CheckFile(Call->Path, &Reply->Value);
            break;

        case PawGuardSetDog:
            PgSetDog(Call->Value != 0);
            Reply->Error = PgWriteValue(L"Dog", Call->Value != 0);
            break;

        case PawGuardSetLearn:
            PgSetLearn(Call->Value != 0);
            Reply->Error = PgWriteValue(L"Learn", Call->Value != 0);
            break;

        case PawGuardGetNote:
            Reply->Error = PgGetNote(Call->Value, &Reply->Item);
            break;

        case PawGuardForgetNotes:
            Reply->Error = PgForgetNotes(Call->Path);
            break;

        case PawGuardNotesFile:
            Reply->Error = PgNotesFile(Reply->Item.Path, _countof(Reply->Item.Path));
            break;

        case PawGuardNextBark:
            Reply->Error = PgNextBark(&Reply->Item);
            break;

        case PawGuardAnswerBark:
            Reply->Error = PgAnswerBark(Call->Id, Call->Value != 0, &Reply->Item);
            break;

        case PawGuardAskDriver:
            /* With the scanner off nobody would be turned away either */
            if (Enabled)
                Reply->Error = PgAskDriver(Call->Path, &Reply->Item.Id);
            else
                Reply->Item.Id = 0;
            break;

        case PawGuardDriverAnswer:
            if (!Enabled || !Call->Id)
                Reply->Value = PAWGUARD_ASK_YES;
            else
                Reply->Error = PgDriverAnswer(Call->Id, &Reply->Value);
            break;

        case PawGuardNextDriver:
            Reply->Error = PgNextDriver(&Reply->Item);
            break;

        case PawGuardGetDriver:
            Reply->Error = PgGetDriver(Call->Value, &Reply->Item);
            break;

        case PawGuardSetDriver:
            Reply->Error = PgSetDriver(Call->Id, Call->Value != 0, &Reply->Value);
            break;

        case PawGuardSetDriverCheck:
            PgSetDriverCheck(Call->Value != 0);
            Reply->Error = PgWriteValue(L"DriverCheck", Call->Value != 0);
            break;

        default:
            Reply->Error = ERROR_INVALID_FUNCTION;
            break;
    }
}

/* Only administrators and the system may call: the pipe's security says so */
static
BOOL
MakePipeSecurity(PSECURITY_DESCRIPTOR sd, PACL pAcl, DWORD cbAcl)
{
    SID_IDENTIFIER_AUTHORITY Authority = { SECURITY_NT_AUTHORITY };
    PSID pSystem = NULL, pAdmins = NULL;

    return AllocateAndInitializeSid(&Authority, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &pSystem) &&
           AllocateAndInitializeSid(&Authority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                    0, 0, 0, 0, 0, 0, &pAdmins) &&
           InitializeAcl(pAcl, cbAcl, ACL_REVISION) &&
           AddAccessAllowedAce(pAcl, ACL_REVISION, FILE_ALL_ACCESS, pSystem) &&
           AddAccessAllowedAce(pAcl, ACL_REVISION, FILE_ALL_ACCESS, pAdmins) &&
           InitializeSecurityDescriptor(sd, SECURITY_DESCRIPTOR_REVISION) &&
           SetSecurityDescriptorDacl(sd, TRUE, pAcl, FALSE);
}

static
DWORD
WINAPI
PipeThread(PVOID Parameter)
{
    static PAWGUARD_CALL Call;
    static PAWGUARD_REPLY Reply;
    SECURITY_DESCRIPTOR sd;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), &sd, FALSE };
    ULONG_PTR AclBuffer[32];
    HANDLE hPipe;
    DWORD cb;

    if (!MakePipeSecurity(&sd, (PACL)AclBuffer, sizeof(AclBuffer)))
        return GetLastError();

    hPipe = CreateNamedPipeW(PAWGUARD_PIPE_NAME, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                             PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
                             1, sizeof(Reply), sizeof(Call), 0, &sa);
    if (hPipe == INVALID_HANDLE_VALUE)
        return GetLastError();

    for (;;)
    {
        if (!ConnectNamedPipe(hPipe, NULL) && GetLastError() != ERROR_PIPE_CONNECTED)
        {
            Sleep(100);
            DisconnectNamedPipe(hPipe);
            continue;
        }
        if (ReadFile(hPipe, &Call, sizeof(Call), &cb, NULL) && cb == sizeof(Call))
        {
            ZeroMemory(&Reply, sizeof(Reply));
            AnswerCall(&Call, &Reply);
            WriteFile(hPipe, &Reply, sizeof(Reply), &cb, NULL);
            FlushFileBuffers(hPipe);
        }
        DisconnectNamedPipe(hPipe);
    }
}

/* SERVICE ********************************************************************/

static
VOID
SetState(DWORD dwState)
{
    ServiceStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    ServiceStatus.dwCurrentState = dwState;
    ServiceStatus.dwControlsAccepted = dwState == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    ServiceStatus.dwWaitHint = 5000;
    SetServiceStatus(hStatus, &ServiceStatus);
}

static
DWORD
WINAPI
ControlHandler(DWORD dwControl, DWORD dwEventType, LPVOID lpEventData, LPVOID lpContext)
{
    switch (dwControl)
    {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            SetState(SERVICE_STOP_PENDING);
            SetEvent(hStopEvent);
            return NO_ERROR;

        case SERVICE_CONTROL_INTERROGATE:
            SetServiceStatus(hStatus, &ServiceStatus);
            return NO_ERROR;

        case PG_CONTROL_FETCH:
            PgFetchNow();
            return NO_ERROR;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

static
VOID
WINAPI
ServiceMain(DWORD argc, LPWSTR *argv)
{
    HANDLE hThread;

    hStatus = RegisterServiceCtrlHandlerExW(ServiceName, ControlHandler, NULL);
    if (!hStatus)
        return;

    SetState(SERVICE_START_PENDING);
    hStopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    InitializeCriticalSection(&AlertLock);
    InitializeCriticalSection(&SwitchLock);
    PgInitLocker();
    PgInitKnown();
    PgInitScan();
    PgInitChecked();
    PgInitDog();
    PgInitEngines(hStopEvent, PgReadValue(L"LessMemory", IsSmallPc()));
    PgInitLater(hStopEvent);
    PgInitFresh(hStopEvent);
    PgInitDrivers(hStopEvent);

    hThread = CreateThread(NULL, 0, PipeThread, NULL, 0, NULL);
    if (hThread)
        CloseHandle(hThread);
    if (PgReadValue(L"Enabled", 1))
        SwitchGuard(TRUE, FALSE);
    SetState(SERVICE_RUNNING);

    /* Look for a newer wanted list every now and then */
    while (WaitForSingleObject(hStopEvent, 15000) == WAIT_TIMEOUT)
    {
        PgLoadWanted();
        PgLoadChecked();
        PgSaveKnown(FALSE);
    }

    PgSaveKnown(TRUE);
    PgSetDog(FALSE);
    SwitchGuard(FALSE, FALSE);
    SetState(SERVICE_STOPPED);
}

int
wmain(int argc, WCHAR *argv[])
{
    SERVICE_TABLE_ENTRYW Table[] =
    {
        { ServiceName, ServiceMain },
        { NULL, NULL }
    };

    StartServiceCtrlDispatcherW(Table);
    return 0;
}
