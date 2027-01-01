/* pausestress.c: pauses threads, reads their registers and lets them go, over and over,
 * the way Chromium's built-in profiler does. A watchdog says which call got stuck.
 * License: MIT */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

#define KINDS 7
static int Used = 4;
#define SECONDS 10

static const char *KindNames[KINDS] = { "counting", "sleeping", "short waits", "ping-pong", "memory", "files", "window calls" };
static volatile LONG64 Laps[KINDS];
static volatile LONG Stop;
static HANDLE Threads[KINDS], Ping, Pong;

static volatile LONG Step[2], StepThread[2];
static volatile LONG64 Rounds[2];
static LONG Wrong;
static double Spent[KINDS][6], Slowest[KINDS][6];
static LONG Count[KINDS];

static double Now(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
    return c.QuadPart * 1000.0 / f.QuadPart;
}
static void Took(int Kind, int What, double *Since)
{
    double t = Now(), d = t - *Since;
    *Since = t;
    Spent[Kind][What] += d;
    if (d > Slowest[Kind][What]) Slowest[Kind][What] = d;
}

static DWORD WINAPI Ponger(void *p)
{
    while (!Stop) { WaitForSingleObject(Ping, 100); SetEvent(Pong); }
    return 0;
}

static DWORD WINAPI Worker(void *Param)
{
    int Index = (int)(INT_PTR)Param, Kind = Index % KINDS;
    HANDLE Event = CreateEventA(NULL, FALSE, FALSE, NULL);
    WCHAR Dir[MAX_PATH];
    while (!Stop)
    {
        int i;
        switch (Kind)
        {
            case 0: for (i = 0; i < 100000; i++) __asm__ volatile("pause"); break;
            case 1: Sleep(1); break;
            case 2: WaitForSingleObject(Event, 1); break;
            case 3: SetEvent(Ping); WaitForSingleObject(Pong, 100); break;
            case 4:
            {
                char *Mem = VirtualAlloc(NULL, 0x10000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
                if (Mem) { for (i = 0; i < 0x10000; i += 4096) Mem[i] = 1; VirtualFree(Mem, 0, MEM_RELEASE); }
                break;
            }
            case 5: GetSystemDirectoryW(Dir, MAX_PATH); GetFileAttributesW(Dir); break;
            case 6: { MSG Msg; PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE); break; }
        }
        InterlockedIncrement64(&Laps[Index]);
    }
    return 0;
}

static DWORD WINAPI Pauser(void *Param)
{
    int Me = (int)(INT_PTR)Param, Next = Me;
    while (!Stop)
    {
        /* two pausers never take the same thread */
        int Target = Next % (Used);
        CONTEXT Context;
        LONG64 Before, After;
        double t;
        int Kind = Target % KINDS;
        Next += 2;
        if (Next >= Used) Next = Me;
        StepThread[Me] = Target;

        t = Now();
        Step[Me] = 1;
        if (SuspendThread(Threads[Target]) != 0) InterlockedIncrement(&Wrong);
        Took(Kind, 1, &t);
        memset(&Context, 0, sizeof(Context));
        Context.ContextFlags = CONTEXT_FULL;
        Step[Me] = 2;
        if (!GetThreadContext(Threads[Target], &Context)) InterlockedIncrement(&Wrong);
        Took(Kind, 2, &t);
        /* From here on it has to stand still */
        Before = Laps[Target];
        Step[Me] = 3;
        if ((Rounds[Me] & 15) == 0) Sleep(2);
        After = Laps[Target];
        if (Before != After) { InterlockedIncrement(&Wrong); printf("WRONG %s went on while paused\n", KindNames[Target % KINDS]); }
        t = Now();
        Step[Me] = 4;
        if (ResumeThread(Threads[Target]) != 1) InterlockedIncrement(&Wrong);
        Took(Kind, 4, &t);
        InterlockedIncrement(&Count[Kind]);
        Step[Me] = 5;
        InterlockedIncrement64(&Rounds[Me]);
        if ((Rounds[Me] & 7) == 0) SwitchToThread();
    }
    return 0;
}

int main(int argc, char **argv)
{
    /* Without "heavy" only one thread is busy all the time, so there are idle cores */
    static const char *Steps[] = { "start", "SuspendThread", "GetThreadContext", "looking", "ResumeThread", "between" };
    LONG64 LastRounds[2] = { 0, 0 }, LastLaps[KINDS] = { 0 };
    int i, s, Stuck[2] = { 0, 0 };
    char Line[300];
    SYSTEM_INFO Info;
    if (argc > 1) Used = KINDS;
    GetSystemInfo(&Info);
    setvbuf(stdout, NULL, _IONBF, 0);
    Ping = CreateEventA(NULL, FALSE, FALSE, NULL);
    Pong = CreateEventA(NULL, FALSE, FALSE, NULL);
    CreateThread(NULL, 0, Ponger, NULL, 0, NULL);
    for (i = 0; i < Used; i++) Threads[i] = CreateThread(NULL, 0, Worker, (void *)(INT_PTR)i, 0, NULL);
    Sleep(200);
    for (i = 0; i < 2; i++) CreateThread(NULL, 0, Pauser, (void *)(INT_PTR)i, 0, NULL);

    for (s = 1; s <= SECONDS; s++)
    {
        Sleep(1000);
        for (i = 0; i < 2; i++)
        {
            Stuck[i] = (Rounds[i] == LastRounds[i]) ? Stuck[i] + 1 : 0;
            LastRounds[i] = Rounds[i];
            if (Stuck[i] == 4)
            {
                sprintf(Line, "pausestress: WRONG stuck in %s, thread \"%s\", after %ld rounds\n",
                        Steps[Step[i]], KindNames[StepThread[i] % KINDS], (long)Rounds[i]);
                printf("%s", Line); OutputDebugStringA(Line);
                InterlockedIncrement(&Wrong);
            }
        }
    }
    for (i = 0; i < Used; i++)
        if (Laps[i] == LastLaps[i]) { printf("WRONG %s never ran\n", KindNames[i % KINDS]); Wrong++; }
    for (i = 0; i < Used; i++)
    {
        int n = Count[i] ? Count[i] : 1;
        sprintf(Line, "  %-12s %6ld times, ms on average (slowest): pause %.2f (%.0f), registers %.2f (%.0f), go on %.2f (%.0f)\n",
                KindNames[i], Count[i], Spent[i][1] / n, Slowest[i][1], Spent[i][2] / n, Slowest[i][2], Spent[i][4] / n, Slowest[i][4]);
        printf("%s", Line); OutputDebugStringA(Line);
    }
    sprintf(Line, "pausestress: %ld wrong, %lu cores, %ld + %ld rounds\n", Wrong, Info.dwNumberOfProcessors, (long)Rounds[0], (long)Rounds[1]);
    printf("%s", Line); OutputDebugStringA(Line);
    ExitProcess(Wrong != 0);
}
