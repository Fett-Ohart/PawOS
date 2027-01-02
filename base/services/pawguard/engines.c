/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Starts the scanner engines, fences them in, and asks them
 *
 * An engine reads files made by attackers, so it is the part that may get tricked. It runs as a
 * program of its own that can't start others and has no privileges left, and it only sees the
 * bytes we copy into memory for it. If it breaks or gets stuck, it is started again, and until
 * then the other engine and the wanted list go on alone.
 *
 * ClamAV is thorough and slow, a big program can take it a quarter of a minute. So it has two
 * lanes, each with its own piece of memory: when somebody can't wait any longer, the file stays
 * in its lane until ClamAV is done with it, and the next one takes the other lane.
 */

#include "pawguard.h"
#include <psapi.h>
#include "engines/engine.h"

#define SCANNER_COUNT       2       /* the engines that look for bad things */
#define ENGINE_COUNT        3
#define SIGNER              2       /* the one that looks at signatures. Keeps quiet otherwise. */
#define CLAM                0
#define YARA                1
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
    ULONG Lanes;                    /* an older pawclam.exe has one */
    BOOL OneLane;                   /* and doesn't start if it is asked for more */
    ULONGLONG Lists;                /* which rules it has or is loading, 0 if there are none */
    CRITICAL_SECTION Lock;          /* short: for the handles above and for sending requests */
    volatile LONG Ready;
} ENGINE, *PENGINE;

static ENGINE Engines[ENGINE_COUNT] =
{
    { L"pawclam.exe", L"ClamAV", TRUE },
    { L"pawyara.exe", L"YARA-X", FALSE },
    { L"pawsign.exe", L"Signer", FALSE },
};
/* What the engines look at, they may only read it. ClamAV has its own, YARA-X and the signer share one. */
static HANDLE hLaneMemory, hSmallMemory;
static PBYTE LaneMemory, SmallMemory;
static PG_LANE Lanes[PG_LANES];
static CRITICAL_SECTION LaneLock;   /* short: who has which lane */
static CRITICAL_SECTION SmallLock;  /* one file at a time for YARA-X and the signer, they are quick */
static CRITICAL_SECTION StartLock;  /* one start at a time. Never taken together with the others: starting loads files. */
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
    BOOL bStarted = FALSE, bClam = Engine == &Engines[CLAM];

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
        DuplicateHandle(GetCurrentProcess(), bClam ? hLaneMemory : hSmallMemory, GetCurrentProcess(), &hView, FILE_MAP_READ, TRUE, 0))
    {
        ZeroMemory(&Startup, sizeof(Startup));
        Startup.cb = sizeof(Startup);
        Startup.dwFlags = STARTF_USESTDHANDLES;
        Startup.hStdInput = hInput;
        Startup.hStdOutput = hOutput;
        StringCchPrintfW(szCommand, _countof(szCommand), L"\"%s\" %Iu %lu \"%s\\Rules\"%s%s", szProgram,
                         (SIZE_T)hView, PG_ENGINE_MEMORY, szFolder, bClam && !Engine->OneLane ? L" lanes" : L"", Engine->IsLight ? L" light" : L"");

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

/* Tells one set of rules from another: names, sizes and times of the files. 0 without any. */
static
ULONGLONG
RulesOf(PENGINE Engine)
{
    WCHAR szPath[MAX_PATH];
    WIN32_FIND_DATAW Find;
    ULONGLONG Id = 0, One;
    HANDLE hFind;
    PCWSTR Dot, c;

    StringCchPrintfW(szPath, _countof(szPath), L"%s\\%s\\Rules\\*", szEngines, Engine->Folder);
    hFind = FindFirstFileW(szPath, &Find);
    if (hFind == INVALID_HANDLE_VALUE)
        return 0;
    do
    {
        /* Only what an engine loads: ClamAV's lists and ours. The updater keeps notes of its own there. */
        Dot = wcsrchr(Find.cFileName, '.');
        if ((Find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !Dot || !_wcsicmp(Dot, L".dat") ||
            !_wcsicmp(Dot, L".new") || !_wcsicmp(Dot, L".sign"))
        {
            continue;
        }
        One = 0xCBF29CE484222325ULL;
        for (c = Find.cFileName; *c; c++)
            One = (One ^ towlower(*c)) * 0x100000001B3ULL;
        One = (One ^ Find.nFileSizeLow) * 0x100000001B3ULL;
        One = (One ^ Find.ftLastWriteTime.dwLowDateTime) * 0x100000001B3ULL;
        One = (One ^ Find.ftLastWriteTime.dwHighDateTime) * 0x100000001B3ULL;
        Id += One;              /* in whatever order the files come */
    }
    while (FindNextFileW(hFind, &Find));
    FindClose(hFind);
    return Id && Engine->CanBeLight && LessMemory ? Id ^ 1 : Id;
}

/* Everybody who waits for this engine hears that there is no answer. Engine->Lock is held. */
static
VOID
LetGo(PENGINE Engine)
{
    ULONG i;

    if (Engine == &Engines[CLAM])
    {
        for (i = 0; i < PG_LANES; i++)
        {
            Lanes[i].Answer.Verdict = PG_ENGINE_GONE;
            SetEvent(Lanes[i].hAnswered);
        }
    }
    Engine->Answer.Verdict = PG_ENGINE_GONE;
    SetEvent(Engine->hAnswered);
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
    DWORD cb, dwPause = 2000, dwWait, dwExit;
    BOOL bWasReady;
    ULONG Lane;

    for (;;)
    {
        Engine->Lists = RulesOf(Engine);
        bWasReady = FALSE;
        if (StartEngine(Engine))
        {
            while (ReadFile(Engine->hAnswer, &Answer, sizeof(Answer), &cb, NULL) && cb == sizeof(Answer))
            {
                Answer.Name[sizeof(Answer.Name) - 1] = 0;
                if (Engine->CanBeLight && Engine->IsLight != (LessMemory != 0))
                    break;          /* the switch moved while it was loading */
                Lane = PG_ANSWER_LANE(Answer.Verdict);
                Answer.Verdict = PG_ANSWER_VERDICT(Answer.Verdict);
                if (Answer.Verdict == PG_ENGINE_READY)
                {
                    bWasReady = TRUE;
                    Engine->Rules = Answer.Level;
                    Engine->Lanes = Lane + 1;
                    SetPriorityClass(Engine->hProcess, NORMAL_PRIORITY_CLASS);
                    if (Engine != &Engines[SIGNER])
                        InterlockedIncrement(&Turn);
                    InterlockedExchange(&Engine->Ready, TRUE);
                    if (Engine != &Engines[SIGNER])
                        InterlockedIncrement(&Turn);
                    dwPause = 2000;
                }
                else if (Engine != &Engines[CLAM])
                {
                    Engine->Answer = Answer;
                    SetEvent(Engine->hAnswered);
                }
                else if (Lane < PG_LANES)
                {
                    Lanes[Lane].Answer = Answer;
                    SetEvent(Lanes[Lane].hAnswered);
                }
            }

            /* 1: it doesn't understand how it was called. The next try is the other way. */
            if (!bWasReady && Engine == &Engines[CLAM] && WaitForSingleObject(Engine->hProcess, 2000) == WAIT_OBJECT_0 &&
                GetExitCodeProcess(Engine->hProcess, &dwExit) && dwExit == 1)
            {
                Engine->OneLane = !Engine->OneLane;
            }

            EnterCriticalSection(&Engine->Lock);
            StopEngine(Engine);
            LetGo(Engine);
            LeaveCriticalSection(&Engine->Lock);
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

/* Its thread sees the end and starts a new one */
static
VOID
EndEngine(PENGINE Engine)
{
    EnterCriticalSection(&Engine->Lock);
    InterlockedExchange(&Engine->Ready, FALSE);
    if (Engine->hProcess)
        TerminateProcess(Engine->hProcess, 1);
    LeaveCriticalSection(&Engine->Lock);
}

/* Its rules are new: its thread sees the end and starts it again. If it isn't running, because
   there were no rules yet, the thread stops waiting. */
VOID
PgReloadEngine(PCWSTR Folder)
{
    ULONG i;

    for (i = 0; i < ENGINE_COUNT; i++)
    {
        if (lstrcmpiW(Engines[i].Folder, Folder))
            continue;
        EndEngine(&Engines[i]);
        SetEvent(Engines[i].hWake);
    }
}

VOID
PgInitEngines(HANDLE hStopEvent, BOOL bLessMemory)
{
    HANDLE hThread;
    ULONG i;

    hStop = hStopEvent;
    LessMemory = bLessMemory;
    InitializeCriticalSection(&LaneLock);
    InitializeCriticalSection(&SmallLock);
    InitializeCriticalSection(&StartLock);
    for (i = 0; i < ENGINE_COUNT; i++)
        InitializeCriticalSection(&Engines[i].Lock);
    GetWindowsDirectoryW(szEngines, _countof(szEngines));
    StringCchCatW(szEngines, _countof(szEngines), L"\\PawGuard\\Engines");

    hLaneMemory = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, PG_LANES * PG_ENGINE_MEMORY, NULL);
    if (hLaneMemory)
        LaneMemory = MapViewOfFile(hLaneMemory, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    hSmallMemory = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, PG_ENGINE_MEMORY, NULL);
    if (hSmallMemory)
        SmallMemory = MapViewOfFile(hSmallMemory, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (!LaneMemory || !SmallMemory)
        return;
    for (i = 0; i < PG_LANES; i++)
    {
        Lanes[i].Number = i;
        Lanes[i].hAnswered = CreateEventW(NULL, FALSE, FALSE, NULL);
        Lanes[i].Memory = LaneMemory + i * PG_ENGINE_MEMORY;
    }

    /* The engines inherit this: one that crashes just ends, without a message that waits for a click */
    SetErrorMode(SetErrorMode(0) | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);

    for (i = 0; i < ENGINE_COUNT; i++)
    {
        Engines[i].hAnswered = CreateEventW(NULL, FALSE, FALSE, NULL);
        Engines[i].hWake = CreateEventW(NULL, FALSE, FALSE, NULL);
        Engines[i].Lists = RulesOf(&Engines[i]);        /* known before anybody asks */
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
    for (i = 0; i < ENGINE_COUNT; i++)
    {
        if (Engines[i].CanBeLight)
            EndEngine(&Engines[i]);
    }
}

/* What the engines use right now, in MB. *pLoading: one of them is still reading its rules. */
ULONG
PgEngineMemory(PBOOL pLoading)
{
    PROCESS_MEMORY_COUNTERS Counters;
    SIZE_T Bytes = 0;
    ULONG i;

    *pLoading = FALSE;
    for (i = 0; i < ENGINE_COUNT; i++)
    {
        EnterCriticalSection(&Engines[i].Lock);
        if (Engines[i].hProcess)
        {
            if (GetProcessMemoryInfo(Engines[i].hProcess, &Counters, sizeof(Counters)))
                Bytes += Counters.PagefileUsage;
            if (!Engines[i].Ready)
                *pLoading = TRUE;
        }
        LeaveCriticalSection(&Engines[i].Lock);
    }
    return (ULONG)(Bytes / (1024 * 1024));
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

/* Which rules there are, whether they are loaded yet or not */
ULONGLONG
PgLists(VOID)
{
    return Engines[CLAM].Lists * 3 + Engines[YARA].Lists;
}

BOOL
PgHasBigList(VOID)
{
    return Engines[CLAM].Lists != 0;
}

BOOL
PgEnginesReady(VOID)
{
    return Engines[YARA].Ready && (Engines[CLAM].Ready || !PgHasBigList());
}

/* LANES **********************************************************************/

/* Waits up to dwWait ms for a free lane, or for the one that has the same file already: then the
   result is NULL and *pSame is TRUE. bQuiet: nobody is waiting, so the other lane has to be free, too.
   Without bPatient it gives up at once if all lanes are taken by files that take long. */
PPG_LANE
PgTakeLane(const BYTE *Hash, DWORD dwWait, BOOL bQuiet, BOOL bPatient, PBOOL pSame)
{
    DWORD Start = GetTickCount();
    PPG_LANE Free, Same;
    ULONG i, Count, Late;

    *pSame = FALSE;
    if (!LaneMemory || !SmallMemory)
        return NULL;
    for (;;)
    {
        Free = Same = NULL;
        EnterCriticalSection(&LaneLock);
        for (i = 0, Count = Late = 0; i < PG_LANES; i++)
        {
            if (Lanes[i].bTaken && (Lanes[i].bLate || Lanes[i].bQuiet))
                Late++;
            if (Lanes[i].bTaken && !memcmp(Lanes[i].Finding.Hash, Hash, PG_HASH_SIZE))
                Same = &Lanes[i];
            /* Without lanes of its own, ClamAV can only work in the first one */
            if (!Lanes[i].bTaken && (i == 0 || !Engines[CLAM].Ready || Engines[CLAM].Lanes > i))
            {
                Free = &Lanes[i];
                Count++;
            }
        }
        if (Same)
        {
            *pSame = TRUE;
            if (Same->bLate)
                Same = NULL;        /* whoever started with it has given up waiting, too */
            Free = NULL;
        }
        else if (*pSame)
        {
            Free = NULL;            /* it is done */
        }
        else if (Free && bQuiet && Count < PG_LANES && Engines[CLAM].Lanes > 1)
        {
            Free = NULL;
        }
        if (Free)
        {
            Free->bTaken = TRUE;
            Free->bLate = FALSE;
            Free->bQuiet = bQuiet;
            ZeroMemory(&Free->Finding, sizeof(Free->Finding));
            CopyMemory(Free->Finding.Hash, Hash, PG_HASH_SIZE);
            Free->Path[0] = 0;
        }
        LeaveCriticalSection(&LaneLock);

        /* Those that take long are in all of them. No use waiting for that. */
        if (!Free && !*pSame && Late && Late + Count >= min(Engines[CLAM].Lanes, PG_LANES) && !bPatient)
            return NULL;
        if (Free || (*pSame && !Same) || GetTickCount() - Start >= dwWait)
            return Free;
        Sleep(20);
    }
}

VOID
PgLeaveLane(PPG_LANE Lane)
{
    EnterCriticalSection(&LaneLock);
    Lane->bTaken = FALSE;
    LeaveCriticalSection(&LaneLock);
}

/* From now on nobody waits for it, so it only gets what others leave over */
VOID
PgMakeLaneLate(PPG_LANE Lane)
{
    PENGINE Clam = &Engines[CLAM];
    ULONG Request = PG_REQUEST(Lane->Number, 0) | PG_REQUEST_QUIET;
    DWORD cb;

    EnterCriticalSection(&LaneLock);
    Lane->bLate = TRUE;
    Lane->bQuiet = TRUE;
    LeaveCriticalSection(&LaneLock);

    EnterCriticalSection(&Clam->Lock);
    if (Clam->Ready && Clam->Lanes > 1)
        WriteFile(Clam->hRequest, &Request, sizeof(Request), &cb, NULL);
    LeaveCriticalSection(&Clam->Lock);
}

static
BOOL
Send(PENGINE Engine, HANDLE hAnswered, PPG_ENGINE_ANSWER Answer, ULONG Request)
{
    BOOL bSent;
    DWORD cb;

    EnterCriticalSection(&Engine->Lock);
    ResetEvent(hAnswered);
    Answer->Verdict = PG_ENGINE_GONE;
    bSent = Engine->Ready && WriteFile(Engine->hRequest, &Request, sizeof(Request), &cb, NULL);
    LeaveCriticalSection(&Engine->Lock);
    return bSent;
}

/* Engine is YARA-X or the signer, SmallLock is held, and the question is in SmallMemory */
static
VOID
AskSmall(PENGINE Engine, ULONG Size)
{
    if (!Send(Engine, Engine->hAnswered, &Engine->Answer, Size))
        return;
    if (WaitForSingleObject(Engine->hAnswered, ANSWER_TIMEOUT) != WAIT_OBJECT_0)
    {
        Engine->Answer.Verdict = PG_ENGINE_GONE;
        EndEngine(Engine);
    }
}

/* Gives the first Size bytes of the lane to YARA-X alone */
VOID
PgAskSecond(PPG_LANE Lane, ULONG Size)
{
    EnterCriticalSection(&SmallLock);
    if (Engines[YARA].Ready)
    {
        CopyMemory(SmallMemory, Lane->Memory, Size);
        AskSmall(&Engines[YARA], Size);
        Lane->Second = Engines[YARA].Answer;
    }
    else
    {
        Lane->Second.Verdict = PG_ENGINE_GONE;
    }
    LeaveCriticalSection(&SmallLock);
}

/* And to both engines. YARA-X has answered when this returns. */
VOID
PgAskLane(PPG_LANE Lane, ULONG Size)
{
    Lane->Lists = PgLists();
    Lane->bWeak = !PgHasBigList();
    Lane->bAsked = Send(&Engines[CLAM], Lane->hAnswered, &Lane->Answer,
                        PG_REQUEST(Lane->Number, Size) | (Lane->bQuiet && Engines[CLAM].Lanes > 1 ? PG_REQUEST_QUIET : 0));
    PgAskSecond(Lane, Size);
}

/* FALSE: ClamAV isn't done yet */
BOOL
PgWaitLane(PPG_LANE Lane, DWORD dwWait)
{
    if (!Lane->bAsked)
        return TRUE;
    if (WaitForSingleObject(Lane->hAnswered, dwWait) != WAIT_OBJECT_0)
        return FALSE;
    Lane->bAsked = FALSE;
    return TRUE;
}

/* It should have given up by itself long ago */
VOID
PgBreakLane(PPG_LANE Lane)
{
    EndEngine(&Engines[CLAM]);
    WaitForSingleObject(Lane->hAnswered, INFINITE);
    Lane->bAsked = FALSE;
}

static
BOOL
TakeAnswer(const PG_ENGINE_ANSWER *Answer, PPG_FINDING Finding, BOOL bBad)
{
    if (Answer->Verdict != PG_ENGINE_BAD)
        return bBad;
    if (!bBad || Answer->Level > Finding->Level)
    {
        Finding->Level = min(Answer->Level, PAWGUARD_LEVEL_SEVERE);
        MultiByteToWideChar(CP_UTF8, 0, Answer->Name, -1, Finding->Name, _countof(Finding->Name));
        Finding->Name[_countof(Finding->Name) - 1] = 0;
    }
    return TRUE;
}

/* What both said together, once PgWaitLane says that they are done */
ULONG
PgLaneResult(PPG_LANE Lane)
{
    BOOL bBad;

    bBad = TakeAnswer(&Lane->Answer, &Lane->Finding, FALSE);
    if (TakeAnswer(&Lane->Second, &Lane->Finding, bBad))
        return PG_LANE_BAD;
    if (Lane->Second.Verdict == PG_ENGINE_GONE || (!Lane->bWeak && Lane->Answer.Verdict == PG_ENGINE_GONE))
        return PG_LANE_UNKNOWN;
    if (Lane->Second.Verdict == PG_ENGINE_FAILED || Lane->Answer.Verdict == PG_ENGINE_FAILED)
        return PG_LANE_SLOW;
    return PG_LANE_CLEAN;
}

/* The same way to a third program, one that reads signatures. See signer/sign.h */
LONG
PgAskSigner(const VOID *Question, ULONG cb)
{
    PENGINE Engine = &Engines[SIGNER];
    LONG Maker = -1;

    if (!SmallMemory || cb > PG_ENGINE_MEMORY)
        return -1;
    EnterCriticalSection(&SmallLock);
    if (Engine->Ready)
    {
        CopyMemory(SmallMemory, Question, cb);
        AskSmall(Engine, cb);
        if (Engine->Answer.Verdict == PG_ENGINE_CLEAN)
            Maker = (LONG)Engine->Answer.Level;
    }
    LeaveCriticalSection(&SmallLock);
    return Maker;
}
