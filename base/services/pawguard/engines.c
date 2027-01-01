/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Starts the scanner engines, fences them in, and asks them
 *
 * An engine reads files made by attackers, so it is the part that may get tricked. It runs as a
 * program of its own that can't start others and has no privileges left, and it only sees the
 * bytes we copy into memory for it. If it breaks or gets stuck, it is started again, and until
 * then the other engine and the wanted list go on alone.
 */

#include "pawguard.h"
#include <psapi.h>
#include "engines/engine.h"

#define SCANNER_COUNT       2       /* the engines that look for bad things */
#define ENGINE_COUNT        3
#define SIGNER              2       /* the one that looks at signatures. Keeps quiet otherwise. */
#define ANSWER_TIMEOUT      10000
#define MAX_MEMORY          ((SIZE_T)3 * 1024 * 1024 * 1024)

typedef struct _ENGINE
{
    PCWSTR Program;                 /* in %SystemRoot%\PawGuard\Engines\<Folder> */
    PCWSTR Folder;
    BOOL CanBeLight;                /* knows how to use less memory */
    BOOL IsLight;                   /* and was started that way */
    HANDLE hProcess, hJob;
    HANDLE hRequest, hAnswer;       /* our ends of its input and output */
    HANDLE hAnswered;               /* set by the thread when Answer is new */
    HANDLE hWake;                   /* set: start it now, its rules are new */
    PG_ENGINE_ANSWER Answer;
    DWORD ProcessId;
    ULONG Rules;
    volatile LONG Ready;
} ENGINE, *PENGINE;

static ENGINE Engines[ENGINE_COUNT] =
{
    { L"pawclam.exe", L"ClamAV", TRUE },
    { L"pawyara.exe", L"YARA-X", FALSE },
    { L"pawsign.exe", L"Signer", FALSE },
};
static HANDLE hMemory;              /* what the engines look at, they may only read it */
static PBYTE Memory;
static CRITICAL_SECTION AskLock;    /* one file at a time */
static CRITICAL_SECTION StartLock;  /* one start at a time. Never taken together with AskLock: starting loads files. */
static WCHAR szEngines[MAX_PATH];
static HANDLE hStop;
static volatile LONG LessMemory;
static volatile LONG Turn;          /* another number each time an engine gets ready */

/* STARTING *******************************************************************/

/* Our own token without administrator rights and without privileges */
static
HANDLE
MakeWeakToken(VOID)
{
    SID_IDENTIFIER_AUTHORITY Authority = { SECURITY_NT_AUTHORITY };
    SID_AND_ATTRIBUTES Off = { NULL, 0 };
    HANDLE hToken, hWeak = NULL;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY | TOKEN_QUERY, &hToken))
        return NULL;
    if (AllocateAndInitializeSid(&Authority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                 0, 0, 0, 0, 0, 0, &Off.Sid))
    {
        if (!CreateRestrictedToken(hToken, DISABLE_MAX_PRIVILEGE, 1, &Off, 0, NULL, 0, NULL, &hWeak))
            hWeak = NULL;
        FreeSid(Off.Sid);
    }
    CloseHandle(hToken);
    return hWeak;
}

/* One process, no more, that ends with us and can't eat all the memory */
static
HANDLE
MakeFence(VOID)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits;
    HANDLE hJob = CreateJobObjectW(NULL, NULL);

    if (hJob)
    {
        ZeroMemory(&Limits, sizeof(Limits));
        Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
                                                  JOB_OBJECT_LIMIT_PROCESS_MEMORY |
                                                  JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
        Limits.BasicLimitInformation.ActiveProcessLimit = 1;
        Limits.ProcessMemoryLimit = MAX_MEMORY;
        if (!SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)))
        {
            CloseHandle(hJob);
            hJob = NULL;
        }
    }
    return hJob;
}

static
VOID
Drop(PHANDLE phObject)
{
    if (*phObject)
        CloseHandle(*phObject);
    *phObject = NULL;
}

static
VOID
StopEngine(PENGINE Engine)
{
    InterlockedExchange(&Engine->Ready, FALSE);
    if (Engine->hProcess)
    {
        TerminateProcess(Engine->hProcess, 1);
        WaitForSingleObject(Engine->hProcess, 5000);
    }
    Drop(&Engine->hProcess);
    Drop(&Engine->hJob);
    Drop(&Engine->hRequest);
    Drop(&Engine->hAnswer);
    Engine->ProcessId = 0;
}

static
BOOL
StartEngine(PENGINE Engine)
{
    SECURITY_ATTRIBUTES Inherit = { sizeof(Inherit), NULL, TRUE };
    HANDLE hInput = NULL, hOutput = NULL, hView = NULL, hToken;
    WCHAR szProgram[MAX_PATH], szFolder[MAX_PATH], szCommand[3 * MAX_PATH];
    PROCESS_INFORMATION Process;
    STARTUPINFOW Startup;
    BOOL bStarted = FALSE;

    StringCchPrintfW(szFolder, _countof(szFolder), L"%s\\%s", szEngines, Engine->Folder);
    StringCchPrintfW(szProgram, _countof(szProgram), L"%s\\%s", szFolder, Engine->Program);
    if (GetFileAttributesW(szProgram) == INVALID_FILE_ATTRIBUTES)
        return FALSE;

    Engine->IsLight = Engine->CanBeLight && LessMemory;
    hToken = MakeWeakToken();
    Engine->hJob = MakeFence();

    /* No other engine may start meanwhile, it would inherit these handles too */
    EnterCriticalSection(&StartLock);
    if (hToken && Engine->hJob &&
        CreatePipe(&hInput, &Engine->hRequest, &Inherit, 0) &&
        CreatePipe(&Engine->hAnswer, &hOutput, &Inherit, 0) &&
        SetHandleInformation(Engine->hRequest, HANDLE_FLAG_INHERIT, 0) &&
        SetHandleInformation(Engine->hAnswer, HANDLE_FLAG_INHERIT, 0) &&
        DuplicateHandle(GetCurrentProcess(), hMemory, GetCurrentProcess(), &hView, FILE_MAP_READ, TRUE, 0))
    {
        ZeroMemory(&Startup, sizeof(Startup));
        Startup.cb = sizeof(Startup);
        Startup.dwFlags = STARTF_USESTDHANDLES;
        Startup.hStdInput = hInput;
        Startup.hStdOutput = hOutput;
        StringCchPrintfW(szCommand, _countof(szCommand), L"\"%s\" %Iu %lu \"%s\\Rules\"%s", szProgram,
                         (SIZE_T)hView, PG_ENGINE_MEMORY, szFolder, Engine->IsLight ? L" light" : L"");

        /* Fenced in before it runs its first line */
        bStarted = CreateProcessAsUserW(hToken, szProgram, szCommand, NULL, NULL, TRUE,
                                        CREATE_SUSPENDED | CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                                        NULL, szFolder, &Startup, &Process);
        if (bStarted)
        {
            Engine->hProcess = Process.hProcess;
            Engine->ProcessId = Process.dwProcessId;
            if (AssignProcessToJobObject(Engine->hJob, Process.hProcess))
                ResumeThread(Process.hThread);
            else
                bStarted = FALSE;
            CloseHandle(Process.hThread);
        }
    }
    Drop(&hView);
    Drop(&hInput);
    Drop(&hOutput);
    LeaveCriticalSection(&StartLock);
    Drop(&hToken);
    if (!bStarted)
        StopEngine(Engine);
    return bStarted;
}

/* Reads what the engine says, and starts it again when it is gone */
static
DWORD
WINAPI
EngineThread(PVOID Parameter)
{
    PENGINE Engine = Parameter;
    PG_ENGINE_ANSWER Answer;
    HANDLE Wait[2] = { hStop, Engine->hWake };
    DWORD cb, dwPause = 2000, dwWait;

    for (;;)
    {
        if (StartEngine(Engine))
        {
            while (ReadFile(Engine->hAnswer, &Answer, sizeof(Answer), &cb, NULL) && cb == sizeof(Answer))
            {
                Answer.Name[sizeof(Answer.Name) - 1] = 0;
                if (Engine->CanBeLight && Engine->IsLight != (LessMemory != 0))
                    break;          /* the switch moved while it was loading */
                if (Answer.Verdict == PG_ENGINE_READY)
                {
                    Engine->Rules = Answer.Level;
                    SetPriorityClass(Engine->hProcess, NORMAL_PRIORITY_CLASS);
                    if (Engine != &Engines[SIGNER])
                        InterlockedIncrement(&Turn);
                    InterlockedExchange(&Engine->Ready, TRUE);
                    if (Engine != &Engines[SIGNER])
                        InterlockedIncrement(&Turn);
                    dwPause = 2000;
                }
                else
                {
                    Engine->Answer = Answer;
                    SetEvent(Engine->hAnswered);
                }
            }

            /* Whoever is asking right now gets no answer from this one */
            InterlockedExchange(&Engine->Ready, FALSE);
            Engine->Answer.Verdict = PG_ENGINE_FAILED;
            SetEvent(Engine->hAnswered);
            EnterCriticalSection(&AskLock);
            StopEngine(Engine);
            LeaveCriticalSection(&AskLock);
        }

        /* Longer and longer pauses, up to ten minutes, for one that doesn't want to start */
        dwWait = WaitForMultipleObjects(2, Wait, FALSE, dwPause);
        if (dwWait == WAIT_OBJECT_0 + 1)
            dwPause = 2000;
        else if (dwWait == WAIT_TIMEOUT)
            dwPause = min(dwPause * 2, 600000);
        else
            return 0;
    }
}

/* Runs a program that fetches something, and waits for it. bWeak: with as few rights as an
   engine. Returns its exit code, 2 if it couldn't be started or took too long. */
DWORD
PgRunHelper(PCWSTR Program, PCWSTR Arguments, BOOL bWeak, HANDLE hStopEvent, DWORD dwTimeout)
{
    WCHAR szCommand[4 * MAX_PATH];
    PROCESS_INFORMATION Process;
    STARTUPINFOW Startup;
    HANDLE hToken = NULL, hJob, Wait[2];
    DWORD dwResult = 2;
    BOOL bStarted;

    if (GetFileAttributesW(Program) == INVALID_FILE_ATTRIBUTES)
        return 2;
    StringCchPrintfW(szCommand, _countof(szCommand), L"\"%s\" %s", Program, Arguments);
    hJob = MakeFence();
    if (bWeak)
        hToken = MakeWeakToken();
    if (hJob && (hToken || !bWeak))
    {
        ZeroMemory(&Startup, sizeof(Startup));
        Startup.cb = sizeof(Startup);
        if (bWeak)
        {
            bStarted = CreateProcessAsUserW(hToken, Program, szCommand, NULL, NULL, FALSE,
                                            CREATE_SUSPENDED | CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                                            NULL, NULL, &Startup, &Process);
        }
        else
        {
            bStarted = CreateProcessW(Program, szCommand, NULL, NULL, FALSE,
                                      CREATE_SUSPENDED | CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                                      NULL, NULL, &Startup, &Process);
        }
        if (bStarted)
        {
            if (AssignProcessToJobObject(hJob, Process.hProcess))
            {
                ResumeThread(Process.hThread);
                Wait[0] = Process.hProcess;
                Wait[1] = hStopEvent;
                if (WaitForMultipleObjects(2, Wait, FALSE, dwTimeout) == WAIT_OBJECT_0)
                    GetExitCodeProcess(Process.hProcess, &dwResult);
            }
            TerminateProcess(Process.hProcess, 2);
            CloseHandle(Process.hThread);
            CloseHandle(Process.hProcess);
        }
    }
    Drop(&hToken);
    Drop(&hJob);
    return dwResult;
}

/* Its rules are new: its thread sees the end and starts it again. If it isn't running, because
   there were no rules yet, the thread stops waiting. */
VOID
PgReloadEngine(PCWSTR Folder)
{
    ULONG i;

    EnterCriticalSection(&AskLock);
    for (i = 0; i < ENGINE_COUNT; i++)
    {
        if (lstrcmpiW(Engines[i].Folder, Folder))
            continue;
        InterlockedExchange(&Engines[i].Ready, FALSE);
        if (Engines[i].hProcess)
            TerminateProcess(Engines[i].hProcess, 1);
        SetEvent(Engines[i].hWake);
    }
    LeaveCriticalSection(&AskLock);
}

VOID
PgInitEngines(HANDLE hStopEvent, BOOL bLessMemory)
{
    HANDLE hThread;
    ULONG i;

    hStop = hStopEvent;
    LessMemory = bLessMemory;
    InitializeCriticalSection(&AskLock);
    InitializeCriticalSection(&StartLock);
    GetWindowsDirectoryW(szEngines, _countof(szEngines));
    StringCchCatW(szEngines, _countof(szEngines), L"\\PawGuard\\Engines");

    hMemory = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, PG_ENGINE_MEMORY, NULL);
    if (hMemory)
        Memory = MapViewOfFile(hMemory, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (!Memory)
        return;

    /* The engines inherit this: one that crashes just ends, without a message that waits for a click */
    SetErrorMode(SetErrorMode(0) | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);

    for (i = 0; i < ENGINE_COUNT; i++)
    {
        Engines[i].hAnswered = CreateEventW(NULL, FALSE, FALSE, NULL);
        Engines[i].hWake = CreateEventW(NULL, FALSE, FALSE, NULL);
        hThread = CreateThread(NULL, 0, EngineThread, &Engines[i], 0, NULL);
        if (hThread)
            CloseHandle(hThread);
    }
}

/* ASKING *********************************************************************/

/* What the engines load, and what we load to start them, is only compared with the wanted list.
   Asking an engine about a file that the same engine waits for would never end. */
BOOL
PgIsEngine(DWORD ProcessId)
{
    ULONG i;

    if (ProcessId == GetCurrentProcessId())
        return TRUE;
    for (i = 0; i < ENGINE_COUNT; i++)
    {
        if (ProcessId && Engines[i].ProcessId == ProcessId)
            return TRUE;
    }
    return FALSE;
}

/* An engine that can do it starts again with fewer rules, or with all of them. Until it is
   ready, the other engine and the wanted list go on alone. */
VOID
PgSetLessMemory(BOOL bLess)
{
    ULONG i;

    if (InterlockedExchange(&LessMemory, bLess ? 1 : 0) == (bLess ? 1 : 0))
        return;
    EnterCriticalSection(&AskLock);
    for (i = 0; i < ENGINE_COUNT; i++)
    {
        if (!Engines[i].CanBeLight || !Engines[i].hProcess)
            continue;
        InterlockedExchange(&Engines[i].Ready, FALSE);
        TerminateProcess(Engines[i].hProcess, 1);
    }
    LeaveCriticalSection(&AskLock);
}

/* What the engines use right now, in MB. *pLoading: one of them is still reading its rules. */
ULONG
PgEngineMemory(PBOOL pLoading)
{
    static ULONG LastMemory;
    static BOOL bLastLoading;
    PROCESS_MEMORY_COUNTERS Counters;
    SIZE_T Bytes = 0;
    ULONG i;

    /* The window asks every second. It gets the last answer while a file is being looked at. */
    if (!TryEnterCriticalSection(&AskLock))
    {
        *pLoading = bLastLoading;
        return LastMemory;
    }
    *pLoading = FALSE;
    for (i = 0; i < ENGINE_COUNT; i++)
    {
        if (!Engines[i].hProcess)
            continue;
        if (GetProcessMemoryInfo(Engines[i].hProcess, &Counters, sizeof(Counters)))
            Bytes += Counters.PagefileUsage;
        if (!Engines[i].Ready)
            *pLoading = TRUE;
    }
    bLastLoading = *pLoading;
    LastMemory = (ULONG)(Bytes / (1024 * 1024));
    LeaveCriticalSection(&AskLock);
    return LastMemory;
}

ULONG
PgEngineTurn(VOID)
{
    return Turn;
}

ULONG
PgEngineRules(VOID)
{
    ULONG i, Count = 0;

    for (i = 0; i < SCANNER_COUNT; i++)
    {
        if (Engines[i].Ready)
            Count += Engines[i].Rules;
    }
    return Count;
}

/* Returns the memory to copy a file into, or NULL if no engine is ready. PgEndAsk gives it back. */
PBYTE
PgBeginAsk(VOID)
{
    EnterCriticalSection(&AskLock);
    if (Engines[0].Ready || Engines[1].Ready)
        return Memory;
    LeaveCriticalSection(&AskLock);
    return NULL;
}

VOID
PgEndAsk(VOID)
{
    LeaveCriticalSection(&AskLock);
}

/* Returns TRUE if at least one engine says the bytes in the memory are bad.
   *pAllAnswered is FALSE if one of the ready engines had no real answer. */
BOOL
PgAskEngines(ULONG Size, PPG_FINDING Finding, PBOOL pAllAnswered)
{
    BOOL Asked[SCANNER_COUNT], bBad = FALSE;
    PENGINE Engine;
    ULONG i;
    DWORD cb;

    *pAllAnswered = TRUE;

    /* All at once, then wait for all */
    for (i = 0; i < SCANNER_COUNT; i++)
    {
        Engine = &Engines[i];
        ResetEvent(Engine->hAnswered);
        Engine->Answer.Verdict = PG_ENGINE_FAILED;
        Asked[i] = Engine->Ready && WriteFile(Engine->hRequest, &Size, sizeof(Size), &cb, NULL);
    }
    for (i = 0; i < SCANNER_COUNT; i++)
    {
        Engine = &Engines[i];
        if (!Asked[i])
            continue;
        if (WaitForSingleObject(Engine->hAnswered, ANSWER_TIMEOUT) != WAIT_OBJECT_0)
        {
            /* Stuck. Its thread sees the end and starts a new one. */
            InterlockedExchange(&Engine->Ready, FALSE);
            TerminateProcess(Engine->hProcess, 1);
            *pAllAnswered = FALSE;
            continue;
        }
        if (Engine->Answer.Verdict == PG_ENGINE_FAILED)
            *pAllAnswered = FALSE;
        if (Engine->Answer.Verdict == PG_ENGINE_BAD && (!bBad || Engine->Answer.Level > Finding->Level))
        {
            bBad = TRUE;
            Finding->Level = min(Engine->Answer.Level, PAWGUARD_LEVEL_SEVERE);
            MultiByteToWideChar(CP_UTF8, 0, Engine->Answer.Name, -1, Finding->Name, _countof(Finding->Name));
            Finding->Name[_countof(Finding->Name) - 1] = 0;
        }
    }
    return bBad;
}

/* The same way to a third program, one that reads signatures. See signer/sign.h */
LONG
PgAskSigner(const VOID *Question, ULONG cb)
{
    PENGINE Engine = &Engines[SIGNER];
    LONG Maker = -1;
    DWORD cbWritten;

    if (!Memory || cb > PG_ENGINE_MEMORY)
        return -1;
    EnterCriticalSection(&AskLock);
    ResetEvent(Engine->hAnswered);
    Engine->Answer.Verdict = PG_ENGINE_FAILED;
    if (Engine->Ready)
    {
        CopyMemory(Memory, Question, cb);
        if (WriteFile(Engine->hRequest, &cb, sizeof(cb), &cbWritten, NULL))
        {
            if (WaitForSingleObject(Engine->hAnswered, ANSWER_TIMEOUT) != WAIT_OBJECT_0)
            {
                InterlockedExchange(&Engine->Ready, FALSE);
                TerminateProcess(Engine->hProcess, 1);
            }
            else if (Engine->Answer.Verdict == PG_ENGINE_CLEAN)
            {
                Maker = (LONG)Engine->Answer.Level;
            }
        }
    }
    LeaveCriticalSection(&AskLock);
    return Maker;
}
