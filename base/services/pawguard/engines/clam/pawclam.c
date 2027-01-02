/*
 * PROJECT:     Paw Guard's ClamAV engine
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only), like ClamAV itself
 * PURPOSE:     Looks at the bytes that pawguard.exe puts in front of it and names what it finds
 *
 * The conversation is described in ../engine.h. A program of its own, because ClamAV's license
 * doesn't allow linking it with everything YARA-X needs.
 *
 * Like ClamAV itself, and as a special exception to the license, this file may be linked with the
 * OpenSSL library and handed out that way.
 */

#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <clamav.h>

#include "../engine.h"

static HANDLE hInput, hOutput;

#ifndef MAX_TIME
#define MAX_TIME 8000           /* ms for one file, less than an older checker waits */
#define MAX_TIME_LANES 600000   /* a newer one lets the program start meanwhile. Less than PG_STUCK. */
#endif

typedef struct _LANE
{
    HANDLE hThread, hWork;
    const char *Memory;
    unsigned int Number, Length;
} LANE;

static LANE Lanes[PG_LANES];
static CRITICAL_SECTION SendLock;
static struct cl_engine *Engine;
static DWORD MaxTime = MAX_TIME;

static
BOOL
Send(unsigned int Verdict, unsigned int Level, const char *Name)
{
    PG_ENGINE_ANSWER Answer;
    DWORD cb;
    BOOL bOk;

    memset(&Answer, 0, sizeof(Answer));
    Answer.Verdict = Verdict;
    Answer.Level = Level;
    if (Name)
        strncpy(Answer.Name, Name, sizeof(Answer.Name) - 1);
    EnterCriticalSection(&SendLock);
    bOk = WriteFile(hOutput, &Answer, sizeof(Answer), &cb, NULL) && cb == sizeof(Answer);
    LeaveCriticalSection(&SendLock);
    return bOk;
}

/* ClamAV has names, but no threat levels */
static
unsigned int
LevelFromName(const char *Name)
{
    if (strstr(Name, "Eicar") || strstr(Name, "EICAR") || strstr(Name, "Test.File"))
        return 0;
    if (!strncmp(Name, "PUA.", 4) || strstr(Name, ".Adware.") || strstr(Name, ".Tool."))
        return 1;
    if (strstr(Name, ".Ransom") || strstr(Name, ".Rootkit") || strstr(Name, ".Keylogger") ||
        strstr(Name, ".Spyware") || strstr(Name, ".Backdoor"))
    {
        return 3;
    }
    return 2;
}

/* USING LESS MEMORY **********************************************************/

/* More than half of the memory goes to one part: the pattern signatures (type ldb) in
   ClamAV's daily list. In light mode they stay out, everything else is loaded. */
static int bInDaily;

static
int
LeaveOut(const char *Type, const char *Name, unsigned int Custom, void *Context)
{
    return bInDaily && !strcmp(Type, "ldb");
}

/* The callback isn't told which file it is in, so this loads one file at a time */
static
cl_error_t
LoadLight(const char *Folder, struct cl_engine *Engine, unsigned int *Count)
{
    static const char *Kinds[] = { ".cvd", ".cld", ".ndb", ".ldb", ".hdb", ".hsb", ".mdb", ".msb",
                                   ".cdb", ".fp", ".sfp", ".ign2" };
    WIN32_FIND_DATAA Find;
    char Path[MAX_PATH];
    cl_error_t Result = CL_SUCCESS;
    HANDLE hFind;
    int bDaily, i;
    char *Dot;

    cl_engine_set_clcb_sigload(Engine, LeaveOut, NULL);
    /* The daily list first, as ClamAV does: it says which others to ignore */
    for (bDaily = 1; bDaily >= 0; bDaily--)
    {
        snprintf(Path, sizeof(Path), "%s\\*", Folder);
        hFind = FindFirstFileA(Path, &Find);
        if (hFind == INVALID_HANDLE_VALUE)
            return CL_EOPEN;
        do
        {
            bInDaily = !_strnicmp(Find.cFileName, "daily.", 6);
            Dot = strrchr(Find.cFileName, '.');
            if (!Dot || bInDaily != bDaily || (Find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                continue;
            for (i = 0; i < ARRAYSIZE(Kinds) && _stricmp(Dot, Kinds[i]); i++);
            if (i == ARRAYSIZE(Kinds))
                continue;
            if (snprintf(Path, sizeof(Path), "%s\\%s", Folder, Find.cFileName) >= (int)sizeof(Path))
                Result = CL_EOPEN;
            else
                Result = cl_load(Path, Engine, Count, CL_DB_STDOPT);
        } while (Result == CL_SUCCESS && FindNextFileA(hFind, &Find));
        FindClose(hFind);
        if (Result != CL_SUCCESS)
            break;
    }
    return Result;
}

static
struct cl_engine *
LoadEngine(const char *Folder, int bLight, unsigned int *Count)
{
    struct cl_engine *Engine;

    if (cl_init(CL_INIT_DEFAULT) != CL_SUCCESS || !(Engine = cl_engine_new()))
        return NULL;

    /* Pawguard.exe is waiting, and somebody in front of the PC is waiting for it */
    cl_engine_set_num(Engine, CL_ENGINE_MAX_SCANTIME, MaxTime);
    /* ClamAV would remember a file as clean when it ran out of time, and let it
       through at the second try. Pawguard.exe remembers finished checks itself. */
    cl_engine_set_num(Engine, CL_ENGINE_DISABLE_CACHE, 1);
    if ((bLight ? LoadLight(Folder, Engine, Count) : cl_load(Folder, Engine, Count, CL_DB_STDOPT)) != CL_SUCCESS ||
        cl_engine_compile(Engine) != CL_SUCCESS)
    {
        cl_engine_free(Engine);
        return NULL;
    }
    return Engine;
}

static
void
Look(const LANE *Lane)
{
    struct cl_scan_options Options;
    const char *Name = NULL;
    unsigned long Scanned = 0;
    cl_error_t Result = CL_EMEM;
    DWORD Start = GetTickCount();
    cl_fmap_t *Map = cl_fmap_open_memory(Lane->Memory, Lane->Length);

    memset(&Options, 0, sizeof(Options));
    Options.parse = ~0u;
    Options.general = CL_SCAN_GENERAL_HEURISTICS;
    if (Map)
    {
        Result = cl_scanmap_callback(Map, NULL, &Name, &Scanned, Engine, &Options, NULL);
        cl_fmap_close(Map);
        /* ClamAV calls a file clean when it ran out of time */
        if (Result == CL_CLEAN && GetTickCount() - Start >= MaxTime)
            Result = CL_ETIMEOUT;
    }
    if (Result == CL_VIRUS && Name)
        Send(PG_ANSWER(Lane->Number, PG_ENGINE_BAD), LevelFromName(Name), Name);
    else
        Send(PG_ANSWER(Lane->Number, Result == CL_CLEAN ? PG_ENGINE_CLEAN : PG_ENGINE_FAILED), 0, NULL);
}

static
DWORD
WINAPI
LaneThread(LPVOID Parameter)
{
    LANE *Lane = Parameter;

    while (WaitForSingleObject(Lane->hWork, INFINITE) == WAIT_OBJECT_0)
        Look(Lane);
    return 0;
}

int
main(int argc, char **argv)
{
    unsigned int Count = 0, Request, Last, i;
    int bLanes = 0, bLight = 0;
    const char *Memory;
    LANE *Lane;
    size_t Size;
    DWORD cb;

    for (i = 4; i < (unsigned int)argc; i++)
    {
        if (!strcmp(argv[i], "lanes"))
            bLanes = 1;
        else if (!strcmp(argv[i], "light"))
            bLight = 1;
        else
            return 1;
    }
    if (argc < 4)
        return 1;
    InitializeCriticalSection(&SendLock);
    hInput = GetStdHandle(STD_INPUT_HANDLE);
    hOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    Size = (size_t)_strtoui64(argv[2], NULL, 10);
    Last = bLanes ? PG_LANES - 1 : 0;
    if (bLanes)
        MaxTime = MAX_TIME_LANES;
    Memory = MapViewOfFile((HANDLE)(ULONG_PTR)_strtoui64(argv[1], NULL, 10), FILE_MAP_READ, 0, 0, Size * (Last + 1));
    if (!Memory)
        return 2;

    Engine = LoadEngine(argv[3], bLight, &Count);
    if (!Engine)
        return 3;

    for (i = 0; i <= Last; i++)
    {
        Lanes[i].Number = i;
        Lanes[i].Memory = Memory + i * Size;
        Lanes[i].hWork = CreateEventA(NULL, FALSE, FALSE, NULL);
        /* ClamAV goes deep into archives inside of archives */
        Lanes[i].hThread = CreateThread(NULL, 8 * 1024 * 1024, LaneThread, &Lanes[i],
                                        STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        if (!Lanes[i].hWork || !Lanes[i].hThread)
            return 5;
    }
    if (!Send(PG_ANSWER(Last, PG_ENGINE_READY), Count, "ClamAV"))
        return 4;

    while (ReadFile(hInput, &Request, sizeof(Request), &cb, NULL) && cb == sizeof(Request) &&
           PG_REQUEST_LANE(Request) <= Last && PG_REQUEST_SIZE(Request) <= Size)
    {
        Lane = &Lanes[PG_REQUEST_LANE(Request)];
        SetThreadPriority(Lane->hThread, (Request & PG_REQUEST_QUIET) ? THREAD_PRIORITY_LOWEST : THREAD_PRIORITY_NORMAL);
        if (PG_REQUEST_SIZE(Request))
        {
            Lane->Length = PG_REQUEST_SIZE(Request);
            SetEvent(Lane->hWork);
        }
    }
    /* A thread may still be in the middle of something, and nobody needs it any more */
    ExitProcess(0);
}
