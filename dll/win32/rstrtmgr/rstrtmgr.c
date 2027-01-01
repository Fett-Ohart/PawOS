/*
 * PROJECT:     PawOS Restart Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tells installers which programs use the files they want to
 *              replace, closes those programs and starts them again
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * How it finds users of a file: it compares the file with the program and the
 * DLLs of every process. Files that are only open (documents, logs) are not
 * seen. Sessions live in the process that started them; joining one by its key
 * from another process gives an empty session.
 */

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <winuser.h>
#include <winver.h>
#include <winsvc.h>
#include <tlhelp32.h>
#include <restartmanager.h>
#include <strsafe.h>

#define MAX_SESSIONS 64
#define CLOSE_TIMEOUT 30000

/* Not in the header from Wine */
#define RM_FORCE_SHUTDOWN 0x1
#define RM_SHUTDOWN_ONLY_REGISTERED 0x10
#define RM_STATUS_RUNNING 0x1
#define RM_STATUS_STOPPED 0x2
#define RM_STATUS_STOPPED_OTHER 0x4
#define RM_STATUS_RESTARTED 0x8
#define RM_STATUS_ERROR_ON_STOP 0x10
#define RM_STATUS_ERROR_ON_RESTART 0x20

typedef struct _TEXTS
{
    PWSTR *List;
    UINT Count;
} TEXTS, *PTEXTS;

typedef struct _FOUND
{
    RM_PROCESS_INFO Info;
    BOOL WeStopped;
    WCHAR Program[MAX_PATH];
} FOUND, *PFOUND;

typedef struct _SESSION
{
    BOOL Used;
    BOOL Cancelled;
    WCHAR Key[CCH_RM_SESSION_KEY + 1];
    TEXTS Files;
    TEXTS Services;
    RM_UNIQUE_PROCESS *Processes;
    UINT ProcessCount;
    PFOUND Found;
    UINT FoundCount;
} SESSION, *PSESSION;

static CRITICAL_SECTION Lock;
static SESSION Sessions[MAX_SESSIONS];

static PVOID Grow(PVOID Old, SIZE_T Size)
{
    return Old ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Old, Size)
               : HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

static VOID Free(PVOID Memory)
{
    if (Memory)
        HeapFree(GetProcessHeap(), 0, Memory);
}

static DWORD AddText(PTEXTS Texts, PCWSTR Text)
{
    SIZE_T Size = (lstrlenW(Text) + 1) * sizeof(WCHAR);
    PWSTR Copy, *List;

    List = Grow(Texts->List, (Texts->Count + 1) * sizeof(PWSTR));
    if (!List)
        return ERROR_OUTOFMEMORY;
    Texts->List = List;
    Copy = Grow(NULL, Size);
    if (!Copy)
        return ERROR_OUTOFMEMORY;
    CopyMemory(Copy, Text, Size);
    Texts->List[Texts->Count++] = Copy;
    return ERROR_SUCCESS;
}

static VOID FreeTexts(PTEXTS Texts)
{
    while (Texts->Count)
        Free(Texts->List[--Texts->Count]);
    Free(Texts->List);
    Texts->List = NULL;
}

/* Handles are the number in the table plus one. Call with the lock held. */
static PSESSION GetSession(DWORD Handle)
{
    if (!Handle || Handle > MAX_SESSIONS || !Sessions[Handle - 1].Used)
        return NULL;
    return &Sessions[Handle - 1];
}

static DWORD NewSession(DWORD *Handle, PCWSTR Key)
{
    DWORD i, Error = ERROR_MAX_SESSIONS_REACHED;

    EnterCriticalSection(&Lock);
    for (i = 0; i < MAX_SESSIONS; i++)
    {
        if (Sessions[i].Used)
            continue;
        ZeroMemory(&Sessions[i], sizeof(Sessions[i]));
        Sessions[i].Used = TRUE;
        StringCchCopyW(Sessions[i].Key, ARRAYSIZE(Sessions[i].Key), Key);
        *Handle = i + 1;
        Error = ERROR_SUCCESS;
        break;
    }
    LeaveCriticalSection(&Lock);
    return Error;
}

DWORD WINAPI RmStartSession(DWORD *pSessionHandle, DWORD dwSessionFlags, WCHAR strSessionKey[])
{
    static const WCHAR Hex[] = L"0123456789abcdef";
    WCHAR Key[CCH_RM_SESSION_KEY + 1];
    LUID Luid;
    FILETIME Now;
    DWORD Parts[4], i, Error;

    if (!pSessionHandle || !strSessionKey)
        return ERROR_BAD_ARGUMENTS;
    if (dwSessionFlags)
        return ERROR_BAD_ARGUMENTS;

    /* It only has to be different each time, it isn't a secret */
    AllocateLocallyUniqueId(&Luid);
    GetSystemTimeAsFileTime(&Now);
    Parts[0] = Now.dwLowDateTime;
    Parts[1] = Now.dwHighDateTime;
    Parts[2] = Luid.LowPart;
    Parts[3] = GetCurrentProcessId();
    for (i = 0; i < CCH_RM_SESSION_KEY; i++)
        Key[i] = Hex[(Parts[i / 8] >> (4 * (i % 8))) & 15];
    Key[i] = 0;

    Error = NewSession(pSessionHandle, Key);
    if (!Error)
        CopyMemory(strSessionKey, Key, sizeof(Key));
    return Error;
}

DWORD WINAPI RmJoinSession(DWORD *pSessionHandle, const WCHAR strSessionKey[])
{
    DWORD i;

    if (!pSessionHandle || !strSessionKey || lstrlenW(strSessionKey) != CCH_RM_SESSION_KEY)
        return ERROR_BAD_ARGUMENTS;

    EnterCriticalSection(&Lock);
    for (i = 0; i < MAX_SESSIONS; i++)
    {
        if (Sessions[i].Used && !lstrcmpiW(Sessions[i].Key, strSessionKey))
        {
            *pSessionHandle = i + 1;
            LeaveCriticalSection(&Lock);
            return ERROR_SUCCESS;
        }
    }
    LeaveCriticalSection(&Lock);
    return NewSession(pSessionHandle, strSessionKey);
}

DWORD WINAPI RmEndSession(DWORD dwSessionHandle)
{
    PSESSION Session;

    EnterCriticalSection(&Lock);
    Session = GetSession(dwSessionHandle);
    if (Session)
    {
        FreeTexts(&Session->Files);
        FreeTexts(&Session->Services);
        Free(Session->Processes);
        Free(Session->Found);
        ZeroMemory(Session, sizeof(*Session));
    }
    LeaveCriticalSection(&Lock);
    return Session ? ERROR_SUCCESS : ERROR_INVALID_HANDLE;
}

DWORD WINAPI RmRegisterResources(DWORD dwSessionHandle, UINT nFiles, LPCWSTR rgsFileNames[],
                                 UINT nApplications, RM_UNIQUE_PROCESS rgApplications[],
                                 UINT nServices, LPCWSTR rgsServiceNames[])
{
    RM_UNIQUE_PROCESS *Processes;
    WCHAR Path[MAX_PATH], Long[MAX_PATH];
    DWORD Error = ERROR_SUCCESS, Length;
    PSESSION Session;
    UINT i;

    if ((nFiles && !rgsFileNames) || (nApplications && !rgApplications) || (nServices && !rgsServiceNames))
        return ERROR_BAD_ARGUMENTS;

    EnterCriticalSection(&Lock);
    Session = GetSession(dwSessionHandle);
    if (!Session)
        Error = ERROR_INVALID_HANDLE;

    for (i = 0; i < nFiles && !Error; i++)
    {
        if (!rgsFileNames[i])
            Error = ERROR_BAD_ARGUMENTS;
        else
        {
            /* The module lists have long names */
            Length = GetFullPathNameW(rgsFileNames[i], ARRAYSIZE(Path), Path, NULL);
            if (!Length || Length >= ARRAYSIZE(Path))
                continue; /* no module can have such a name here */
            Length = GetLongPathNameW(Path, Long, ARRAYSIZE(Long));
            Error = AddText(&Session->Files, Length && Length < ARRAYSIZE(Long) ? Long : Path);
        }
    }
    for (i = 0; i < nServices && !Error; i++)
        Error = rgsServiceNames[i] ? AddText(&Session->Services, rgsServiceNames[i]) : ERROR_BAD_ARGUMENTS;
    if (nApplications && !Error)
    {
        Processes = Grow(Session->Processes, (Session->ProcessCount + nApplications) * sizeof(*Processes));
        if (Processes)
        {
            CopyMemory(Processes + Session->ProcessCount, rgApplications, nApplications * sizeof(*Processes));
            Session->Processes = Processes;
            Session->ProcessCount += nApplications;
        }
        else
            Error = ERROR_OUTOFMEMORY;
    }
    LeaveCriticalSection(&Lock);
    return Error;
}

static BOOL IsRegisteredFile(PSESSION Session, PCWSTR Path)
{
    UINT i;

    for (i = 0; i < Session->Files.Count; i++)
        if (!lstrcmpiW(Session->Files.List[i], Path))
            return TRUE;
    return FALSE;
}

static BOOL UsesFiles(PSESSION Session, DWORD ProcessId, PCWSTR Program)
{
    MODULEENTRY32W Module;
    HANDLE Snapshot;
    BOOL Uses = FALSE, More;

    if (!Session->Files.Count)
        return FALSE;
    if (Program[0] && IsRegisteredFile(Session, Program))
        return TRUE;

    Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, ProcessId);
    if (Snapshot == INVALID_HANDLE_VALUE)
        return FALSE;
    Module.dwSize = sizeof(Module);
    for (More = Module32FirstW(Snapshot, &Module); More && !Uses; More = Module32NextW(Snapshot, &Module))
        Uses = IsRegisteredFile(Session, Module.szExePath);
    CloseHandle(Snapshot);
    return Uses;
}

/* The service that runs in this process, if there is one */
static BOOL FindService(DWORD ProcessId, PWSTR Name, UINT NameLength, PWSTR Title, UINT TitleLength)
{
    ENUM_SERVICE_STATUS_PROCESSW *Services = NULL;
    DWORD Size = 0, Count = 0, Resume = 0, i;
    BOOL Found = FALSE;
    SC_HANDLE Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE);

    if (!Manager)
        return FALSE;
    EnumServicesStatusExW(Manager, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_ACTIVE, NULL, 0, &Size, &Count, &Resume, NULL);
    if (Size && (Services = Grow(NULL, Size += 4096)))
    {
        Resume = 0;
        if (EnumServicesStatusExW(Manager, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_ACTIVE, (PBYTE)Services, Size, &Size, &Count, &Resume, NULL))
        {
            for (i = 0; i < Count && !Found; i++)
            {
                if (Services[i].ServiceStatusProcess.dwProcessId != ProcessId)
                    continue;
                Found = TRUE;
                StringCchCopyW(Name, NameLength, Services[i].lpServiceName);
                StringCchCopyW(Title, TitleLength, Services[i].lpDisplayName);
            }
        }
        Free(Services);
    }
    CloseServiceHandle(Manager);
    return Found;
}

static BOOL IsRegisteredService(PSESSION Session, PCWSTR Name)
{
    UINT i;

    for (i = 0; i < Session->Services.Count; i++)
        if (!lstrcmpiW(Session->Services.List[i], Name))
            return TRUE;
    return FALSE;
}

typedef struct _WINDOWS
{
    DWORD ProcessId;
    BOOL Main;
    BOOL Any;
    UINT Message;
} WINDOWS, *PWINDOWS;

static BOOL CALLBACK LookAtWindow(HWND hWnd, LPARAM lParam)
{
    PWINDOWS Windows = (PWINDOWS)lParam;
    DWORD ProcessId = 0;

    GetWindowThreadProcessId(hWnd, &ProcessId);
    if (ProcessId == Windows->ProcessId)
    {
        Windows->Any = TRUE;
        if (IsWindowVisible(hWnd) && !GetWindow(hWnd, GW_OWNER))
            Windows->Main = TRUE;
    }
    return TRUE;
}

/* The name people know the program by */
static VOID GetTitle(PCWSTR Program, PCWSTR FileName, PWSTR Title, UINT Length)
{
    struct { WORD Language, CodePage; } *Translation;
    WCHAR Query[64];
    DWORD Size, Handle;
    UINT ValueLength;
    PWSTR Value;
    PVOID Info;

    StringCchCopyW(Title, Length, FileName);
    Size = Program[0] ? GetFileVersionInfoSizeW(Program, &Handle) : 0;
    if (!Size || !(Info = Grow(NULL, Size)))
        return;
    if (GetFileVersionInfoW(Program, 0, Size, Info)
            && VerQueryValueW(Info, L"\\VarFileInfo\\Translation", (PVOID *)&Translation, &ValueLength)
            && ValueLength >= sizeof(*Translation))
    {
        StringCchPrintfW(Query, ARRAYSIZE(Query), L"\\StringFileInfo\\%04x%04x\\FileDescription",
                         Translation->Language, Translation->CodePage);
        if (VerQueryValueW(Info, Query, (PVOID *)&Value, &ValueLength) && ValueLength > 1 && Value[0])
            StringCchCopyW(Title, Length, Value);
    }
    Free(Info);
}

static BOOL IsRegisteredProcess(PSESSION Session, DWORD ProcessId, const FILETIME *Started)
{
    UINT i;

    for (i = 0; i < Session->ProcessCount; i++)
        if (Session->Processes[i].dwProcessId == ProcessId
                && !CompareFileTime(&Session->Processes[i].ProcessStartTime, Started))
            return TRUE;
    return FALSE;
}

/* Fills Session->Found. What we stopped stays in the list for RmRestart. */
static DWORD Search(PSESSION Session, DWORD *Reasons)
{
    WCHAR Program[MAX_PATH], Service[CH_RM_MAX_SVC_NAME + 1], ServiceTitle[CCH_RM_MAX_APP_NAME + 1];
    FILETIME Started, Dummy1, Dummy2, Dummy3;
    PROCESSENTRY32W Entry;
    HANDLE Snapshot, Process;
    DWORD Length, SessionId, OwnSession = 0;
    WINDOWS Windows;
    PFOUND Found;
    UINT i, Kept;
    BOOL More, IsService, Wanted;

    *Reasons = RmRebootReasonNone;
    ProcessIdToSessionId(GetCurrentProcessId(), &OwnSession);

    for (i = Kept = 0; i < Session->FoundCount; i++)
        if (Session->Found[i].WeStopped)
            Session->Found[Kept++] = Session->Found[i];
    Session->FoundCount = Kept;

    if (!Session->Files.Count && !Session->Services.Count && !Session->ProcessCount)
        return ERROR_SUCCESS;

    Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (Snapshot == INVALID_HANDLE_VALUE)
        return GetLastError();
    Entry.dwSize = sizeof(Entry);
    for (More = Process32FirstW(Snapshot, &Entry); More; More = Process32NextW(Snapshot, &Entry))
    {
        if (Entry.th32ProcessID <= 4)
            continue;
        Process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, Entry.th32ProcessID);
        if (!Process)
            continue;
        Length = ARRAYSIZE(Program);
        if (!QueryFullProcessImageNameW(Process, 0, Program, &Length))
            Program[0] = 0;
        ZeroMemory(&Started, sizeof(Started));
        GetProcessTimes(Process, &Started, &Dummy1, &Dummy2, &Dummy3);
        CloseHandle(Process);

        Wanted = IsRegisteredProcess(Session, Entry.th32ProcessID, &Started)
                 || UsesFiles(Session, Entry.th32ProcessID, Program);
        if (!Wanted && !Session->Services.Count)
            continue;
        IsService = FindService(Entry.th32ProcessID, Service, ARRAYSIZE(Service), ServiceTitle, ARRAYSIZE(ServiceTitle));
        if (!Wanted && !(IsService && IsRegisteredService(Session, Service)))
            continue;

        Found = Grow(Session->Found, (Session->FoundCount + 1) * sizeof(*Found));
        if (!Found)
        {
            CloseHandle(Snapshot);
            return ERROR_OUTOFMEMORY;
        }
        Session->Found = Found;
        Found += Session->FoundCount++;
        ZeroMemory(Found, sizeof(*Found));
        Found->Info.Process.dwProcessId = Entry.th32ProcessID;
        Found->Info.Process.ProcessStartTime = Started;
        Found->Info.AppStatus = RM_STATUS_RUNNING;
        StringCchCopyW(Found->Program, ARRAYSIZE(Found->Program), Program);
        Found->Info.TSSessionID = RM_INVALID_TS_SESSION;
        if (ProcessIdToSessionId(Entry.th32ProcessID, &SessionId))
            Found->Info.TSSessionID = SessionId;

        if (IsService)
        {
            Found->Info.ApplicationType = RmService;
            Found->Info.bRestartable = TRUE;
            StringCchCopyW(Found->Info.strServiceShortName, ARRAYSIZE(Found->Info.strServiceShortName), Service);
            StringCchCopyW(Found->Info.strAppName, ARRAYSIZE(Found->Info.strAppName), ServiceTitle);
            continue;
        }

        GetTitle(Program, Entry.szExeFile, Found->Info.strAppName, ARRAYSIZE(Found->Info.strAppName));
        ZeroMemory(&Windows, sizeof(Windows));
        Windows.ProcessId = Entry.th32ProcessID;
        EnumWindows(LookAtWindow, (LPARAM)&Windows);
        if (!lstrcmpiW(Entry.szExeFile, L"explorer.exe"))
        {
            Found->Info.ApplicationType = RmExplorer;
            Found->Info.bRestartable = TRUE;
        }
        else if (!lstrcmpiW(Entry.szExeFile, L"smss.exe") || !lstrcmpiW(Entry.szExeFile, L"csrss.exe")
                 || !lstrcmpiW(Entry.szExeFile, L"winlogon.exe") || !lstrcmpiW(Entry.szExeFile, L"services.exe")
                 || !lstrcmpiW(Entry.szExeFile, L"lsass.exe"))
        {
            Found->Info.ApplicationType = RmCritical;
            *Reasons |= RmRebootReasonCriticalProcess;
        }
        else if (Windows.Main)
            Found->Info.ApplicationType = RmMainWindow;
        else if (Windows.Any)
            Found->Info.ApplicationType = RmOtherWindow;
        else
            Found->Info.ApplicationType = RmUnknownApp;

        if (Entry.th32ProcessID == GetCurrentProcessId())
            *Reasons |= RmRebootReasonDetectedSelf;
        else if (Found->Info.TSSessionID != OwnSession && Found->Info.ApplicationType != RmCritical)
            *Reasons |= RmRebootReasonSessionMismatch;
    }
    CloseHandle(Snapshot);
    return ERROR_SUCCESS;
}

DWORD WINAPI RmGetList(DWORD dwSessionHandle, UINT *pnProcInfoNeeded, UINT *pnProcInfo,
                       RM_PROCESS_INFO rgAffectedApps[], LPDWORD lpdwRebootReasons)
{
    PSESSION Session;
    DWORD Error, Reasons = 0;
    UINT i;

    if (!pnProcInfoNeeded || !pnProcInfo || !lpdwRebootReasons || (*pnProcInfo && !rgAffectedApps))
        return ERROR_BAD_ARGUMENTS;

    EnterCriticalSection(&Lock);
    Session = GetSession(dwSessionHandle);
    if (!Session)
        Error = ERROR_INVALID_HANDLE;
    else if (Session->Cancelled)
        Error = ERROR_CANCELLED;
    else
        Error = Search(Session, &Reasons);
    if (!Error)
    {
        *lpdwRebootReasons = Reasons;
        *pnProcInfoNeeded = Session->FoundCount;
        if (*pnProcInfo < Session->FoundCount)
            Error = ERROR_MORE_DATA;
        else
        {
            *pnProcInfo = Session->FoundCount;
            for (i = 0; i < Session->FoundCount; i++)
                rgAffectedApps[i] = Session->Found[i].Info;
        }
    }
    LeaveCriticalSection(&Lock);
    return Error;
}

static BOOL CALLBACK AskWindow(HWND hWnd, LPARAM lParam)
{
    PWINDOWS Windows = (PWINDOWS)lParam;
    DWORD ProcessId = 0;
    DWORD_PTR Answer = TRUE;

    GetWindowThreadProcessId(hWnd, &ProcessId);
    if (ProcessId != Windows->ProcessId)
        return TRUE;
    if (Windows->Message == WM_CLOSE)
        PostMessageW(hWnd, WM_CLOSE, 0, 0);
    else if (Windows->Message == WM_ENDSESSION)
        SendMessageTimeoutW(hWnd, WM_ENDSESSION, TRUE, ENDSESSION_CLOSEAPP, SMTO_ABORTIFHUNG, 5000, &Answer);
    else if (SendMessageTimeoutW(hWnd, WM_QUERYENDSESSION, 0, ENDSESSION_CLOSEAPP, SMTO_ABORTIFHUNG, 5000, &Answer) && !Answer)
        Windows->Any = TRUE; /* somebody said no */
    return TRUE;
}

static BOOL StopService(PCWSTR Name, BOOL Start)
{
    SERVICE_STATUS Status;
    SC_HANDLE Manager, Service;
    BOOL Done = FALSE;
    UINT i;

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!Manager)
        return FALSE;
    Service = OpenServiceW(Manager, Name, SERVICE_STOP | SERVICE_START | SERVICE_QUERY_STATUS);
    if (Service)
    {
        if (Start)
            Done = StartServiceW(Service, 0, NULL) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING;
        else if (ControlService(Service, SERVICE_CONTROL_STOP, &Status) || GetLastError() == ERROR_SERVICE_NOT_ACTIVE)
        {
            for (i = 0; i < CLOSE_TIMEOUT / 100 && !Done; i++)
            {
                Done = QueryServiceStatus(Service, &Status) && Status.dwCurrentState == SERVICE_STOPPED;
                if (!Done)
                    Sleep(100);
            }
        }
        CloseServiceHandle(Service);
    }
    CloseServiceHandle(Manager);
    return Done;
}

static BOOL StopProgram(PFOUND Found, BOOL Force)
{
    WINDOWS Windows;
    HANDLE Process;
    BOOL Done = FALSE;

    if (Found->Info.ApplicationType == RmService)
        return StopService(Found->Info.strServiceShortName, FALSE);

    Process = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, Found->Info.Process.dwProcessId);
    if (!Process)
        return GetLastError() == ERROR_INVALID_PARAMETER; /* gone already */

    if (Found->Info.ApplicationType == RmMainWindow || Found->Info.ApplicationType == RmOtherWindow)
    {
        /* As at the end of a session: ask everybody first, then tell them */
        ZeroMemory(&Windows, sizeof(Windows));
        Windows.ProcessId = Found->Info.Process.dwProcessId;
        Windows.Message = WM_QUERYENDSESSION;
        EnumWindows(AskWindow, (LPARAM)&Windows);
        if (!Windows.Any)
        {
            Windows.Message = WM_ENDSESSION;
            EnumWindows(AskWindow, (LPARAM)&Windows);
            Windows.Message = WM_CLOSE;
            EnumWindows(AskWindow, (LPARAM)&Windows);
            Done = WaitForSingleObject(Process, CLOSE_TIMEOUT) == WAIT_OBJECT_0;
        }
    }
    /* Explorer keeps its taskbar when asked nicely, and it comes back anyway */
    if (!Done && (Force || Found->Info.ApplicationType == RmExplorer))
        Done = TerminateProcess(Process, 0) && WaitForSingleObject(Process, 5000) == WAIT_OBJECT_0;
    CloseHandle(Process);
    return Done;
}

DWORD WINAPI RmShutdown(DWORD dwSessionHandle, ULONG lActionFlags, RM_WRITE_STATUS_CALLBACK fnStatus)
{
    PSESSION Session;
    DWORD Error, Reasons;
    UINT i;

    if (lActionFlags & ~(RM_FORCE_SHUTDOWN | RM_SHUTDOWN_ONLY_REGISTERED))
        return ERROR_BAD_ARGUMENTS;

    EnterCriticalSection(&Lock);
    Session = GetSession(dwSessionHandle);
    Error = Session ? Search(Session, &Reasons) : ERROR_INVALID_HANDLE;
    if (!Error && (Reasons & RmRebootReasonCriticalProcess))
        Error = ERROR_FAIL_NOACTION_REBOOT;
    if (!Error && (lActionFlags & RM_SHUTDOWN_ONLY_REGISTERED))
    {
        for (i = 0; i < Session->FoundCount; i++)
            if (!Session->Found[i].Info.bRestartable)
                Error = ERROR_FAIL_SHUTDOWN;
    }
    if (!Error)
    {
        for (i = 0; i < Session->FoundCount; i++)
        {
            PFOUND Found = &Session->Found[i];

            if (Session->Cancelled)
            {
                Error = ERROR_CANCELLED;
                break;
            }
            if (!Found->WeStopped && Found->Info.Process.dwProcessId != GetCurrentProcessId())
            {
                if (StopProgram(Found, lActionFlags & RM_FORCE_SHUTDOWN))
                {
                    Found->WeStopped = TRUE;
                    Found->Info.AppStatus = RM_STATUS_STOPPED;
                }
                else
                {
                    Found->Info.AppStatus |= RM_STATUS_ERROR_ON_STOP;
                    Error = ERROR_FAIL_SHUTDOWN;
                }
            }
            if (fnStatus)
                fnStatus((i + 1) * 100 / Session->FoundCount);
        }
    }
    LeaveCriticalSection(&Lock);
    return Error;
}

DWORD WINAPI RmRestart(DWORD dwSessionHandle, DWORD dwRestartFlags, RM_WRITE_STATUS_CALLBACK fnStatus)
{
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    DWORD Error = ERROR_SUCCESS;
    PSESSION Session;
    BOOL Done;
    UINT i;

    if (dwRestartFlags)
        return ERROR_BAD_ARGUMENTS;

    EnterCriticalSection(&Lock);
    Session = GetSession(dwSessionHandle);
    if (!Session)
        Error = ERROR_INVALID_HANDLE;
    for (i = 0; Session && i < Session->FoundCount; i++)
    {
        PFOUND Found = &Session->Found[i];

        /* Like Windows, only what can be started again without losing anything */
        if (Found->WeStopped && Found->Info.bRestartable)
        {
            if (Found->Info.ApplicationType == RmService)
                Done = StopService(Found->Info.strServiceShortName, TRUE);
            else if (Found->Info.ApplicationType == RmExplorer && FindWindowW(L"Shell_TrayWnd", NULL))
                Done = TRUE; /* it came back by itself */
            else
            {
                Done = CreateProcessW(Found->Program, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, &ProcessInfo);
                if (Done)
                {
                    CloseHandle(ProcessInfo.hThread);
                    CloseHandle(ProcessInfo.hProcess);
                }
            }
            Found->WeStopped = FALSE;
            Found->Info.AppStatus |= Done ? RM_STATUS_RESTARTED : RM_STATUS_ERROR_ON_RESTART;
            if (!Done)
                Error = ERROR_FAIL_RESTART;
        }
        if (fnStatus)
            fnStatus((i + 1) * 100 / Session->FoundCount);
    }
    LeaveCriticalSection(&Lock);
    return Error;
}

/* Without the lock: the other thread is holding it while it works */
DWORD WINAPI RmCancelCurrentTask(DWORD dwSessionHandle)
{
    PSESSION Session = GetSession(dwSessionHandle);

    if (!Session)
        return ERROR_INVALID_HANDLE;
    Session->Cancelled = TRUE;
    return ERROR_SUCCESS;
}

/* Filters are only a wish of the caller to leave some program alone */
DWORD WINAPI RmAddFilter(DWORD dwSessionHandle, LPCWSTR strModuleName, RM_UNIQUE_PROCESS *pProcess,
                         LPCWSTR strServiceShortName, RM_FILTER_ACTION FilterAction)
{
    return ERROR_CALL_NOT_IMPLEMENTED;
}

DWORD WINAPI RmRemoveFilter(DWORD dwSessionHandle, LPCWSTR strModuleName, RM_UNIQUE_PROCESS *pProcess,
                            LPCWSTR strServiceShortName)
{
    return ERROR_NOT_FOUND;
}

DWORD WINAPI RmGetFilterList(DWORD dwSessionHandle, PBYTE pbFilterBuf, DWORD cbFilterBuf, LPDWORD cbFilterBufNeeded)
{
    if (!cbFilterBufNeeded)
        return ERROR_BAD_ARGUMENTS;
    *cbFilterBufNeeded = 0;
    return ERROR_SUCCESS;
}

DWORD WINAPI RmReserveHeap(DWORD dwSize)
{
    return ERROR_SUCCESS;
}

BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpReserved)
{
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(hInstance);
        InitializeCriticalSection(&Lock);
    }
    else if (dwReason == DLL_PROCESS_DETACH && !lpReserved)
        DeleteCriticalSection(&Lock);
    return TRUE;
}
