/* lockstress [threads] [seconds] : many threads lock and unlock ranges of one file, the way databases do (SQLite in
 * Firefox and Steam). Checks that an exclusive range has one owner and that nobody waits forever.
 * GPL-2.0-or-later, Rune Paw. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#define SLOTS 4
static volatile LONG Writers[SLOTS], Readers[SLOTS], Bad, Stop, Total, Refused;
static volatile LONG Turns[64];
static char Name[MAX_PATH];
static DWORD WINAPI Work(void *p)
{
    int me = (int)(INT_PTR)p; unsigned r = me * 7919 + 1; OVERLAPPED o; DWORD n; char b[8];
    HANDLE f = CreateFileA(Name, GENERIC_READ | GENERIC_WRITE, 7, NULL, OPEN_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { InterlockedIncrement(&Bad); printf("can't open: %lu\n", GetLastError()); return 1; }
    while (!Stop)
    {
        int s, ex, now;
        r = r * 1103515245 + 12345; s = (r >> 16) % SLOTS; ex = (r >> 20) % 3 == 0; now = (r >> 24) & 1;
        ZeroMemory(&o, sizeof(o)); o.Offset = 0x40000000 + s * 10;
        if (!LockFileEx(f, (ex ? LOCKFILE_EXCLUSIVE_LOCK : 0) | (now ? LOCKFILE_FAIL_IMMEDIATELY : 0), 0, 10, 0, &o))
        {
            if (now && GetLastError() == ERROR_LOCK_VIOLATION) { InterlockedIncrement(&Refused); InterlockedIncrement(&Turns[me]); continue; }
            InterlockedIncrement(&Bad); printf("lock failed: %lu\n", GetLastError()); break;
        }
        if (ex) { if (InterlockedIncrement(&Writers[s]) != 1 || Readers[s]) InterlockedIncrement(&Bad); }
        else { InterlockedIncrement(&Readers[s]); if (Writers[s]) InterlockedIncrement(&Bad); }
        SetFilePointer(f, 0, NULL, FILE_BEGIN); ReadFile(f, b, 1, &n, NULL);
        InterlockedDecrement(ex ? &Writers[s] : &Readers[s]);
        if (!UnlockFileEx(f, 0, 10, 0, &o)) { InterlockedIncrement(&Bad); printf("unlock failed: %lu\n", GetLastError()); break; }
        InterlockedIncrement(&Turns[me]); InterlockedIncrement(&Total);
    }
    CloseHandle(f);
    return 0;
}
int main(int c, char **v)
{
    int n = c > 1 ? atoi(v[1]) : 8, secs = c > 2 ? atoi(v[2]) : 15, i, t, stuck = 0; HANDLE h[64]; LONG last[64] = {0};
    if (n > 64) n = 64;
    GetTempPathA(sizeof(Name) - 20, Name); lstrcatA(Name, "lockstress.tmp");
    for (i = 0; i < n; i++) h[i] = CreateThread(NULL, 0, Work, (void *)(INT_PTR)i, 0, NULL);
    for (t = 0; t < secs; t += 5)
    {
        Sleep(5000);
        for (stuck = i = 0; i < n; i++) { if (Turns[i] == last[i]) stuck++; last[i] = Turns[i]; }
        printf("%d s: %ld locks, %ld refused, %ld wrong, %d threads stuck\n", t + 5, Total, Refused, Bad, stuck); fflush(stdout);
    }
    Stop = 1;
    if (WaitForMultipleObjects(n, h, TRUE, 10000) == WAIT_TIMEOUT) stuck++;
    printf("lockstress: %s\n", Bad || stuck ? "FAILED" : "ok"); fflush(stdout);
    DeleteFileA(Name);
    ExitProcess(Bad || stuck);
}
