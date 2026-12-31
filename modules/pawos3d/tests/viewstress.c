/* viewstress.c: maps, fills and drops views of a shared file from several threads at once
 * and checks that nobody ever sees somebody else's data. Also says how fast it goes.
 * License: MIT */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

#define THREADS 4
#define PAGES 256
static volatile LONG Wrong, Views, Stop;
static HANDLE File;

static DWORD WINAPI Worker(void *Param)
{
    ULONG Me = (ULONG)(ULONG_PTR)Param, Round = 0, i;
    HANDLE Map = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, PAGES * 4096, NULL);
    ULONGLONG Last = 0;
    if (!Map) { InterlockedIncrement(&Wrong); return 1; }
    while (!Stop)
    {
        ULONGLONG *View, *Copy, *Disk, Stamp = ((ULONGLONG)Me << 56) | ((ULONGLONG)++Round << 24);
        /* Every fourth page stays untouched */
        View = MapViewOfFile(Map, FILE_MAP_WRITE, 0, 0, 0);
        if (!View) { InterlockedIncrement(&Wrong); break; }
        for (i = 0; i < PAGES; i++) if ((i & 3) != 3)
        {
            if (Last && View[i * 512] != (Last | i)) { InterlockedIncrement(&Wrong); printf("WRONG page %lu lost what was written\n", i); }
            View[i * 512] = View[i * 512 + 511] = Stamp | i;
        }
        Last = Stamp;
        UnmapViewOfFile(View);
        /* Fresh memory has to be empty: old pages of others would show up here */
        Copy = VirtualAlloc(NULL, PAGES * 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!Copy) { InterlockedIncrement(&Wrong); break; }
        for (i = 0; i < PAGES; i++)
        {
            if (Copy[i * 512] | Copy[i * 512 + 511]) { InterlockedIncrement(&Wrong); printf("WRONG fresh memory isn't empty: %llx\n", Copy[i * 512]); break; }
            Copy[i * 512] = Stamp;
        }
        for (i = 0; i < PAGES; i++) if (Copy[i * 512] != Stamp) { InterlockedIncrement(&Wrong); printf("WRONG somebody wrote into our memory\n"); break; }
        VirtualFree(Copy, 0, MEM_RELEASE);
        /* A view of a program file, copy on write */
        Disk = MapViewOfFile(File, FILE_MAP_COPY, 0, 0, 0);
        if (Disk)
        {
            if (*(WORD *)Disk != 0x5A4D) { InterlockedIncrement(&Wrong); printf("WRONG the file changed\n"); }
            *(WORD *)Disk = (WORD)Me;
            UnmapViewOfFile(Disk);
        }
        InterlockedIncrement(&Views);
    }
    CloseHandle(Map);
    return 0;
}

int main(void)
{
    char Name[MAX_PATH], Line[200];
    HANDLE Disk, Threads[THREADS];
    int i;
    setvbuf(stdout, NULL, _IONBF, 0);
    GetSystemDirectoryA(Name, MAX_PATH); strcat(Name, "\\shell32.dll");
    Disk = CreateFileA(Name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    File = CreateFileMappingA(Disk, NULL, PAGE_WRITECOPY, 0, 0, NULL);
    for (i = 0; i < THREADS; i++) Threads[i] = CreateThread(NULL, 0, Worker, (void *)(ULONG_PTR)(i + 1), 0, NULL);
    Sleep(10000);
    Stop = 1;
    if (WaitForMultipleObjects(THREADS, Threads, TRUE, 10000) != WAIT_OBJECT_0) { Wrong++; printf("WRONG a thread is stuck\n"); }
    sprintf(Line, "viewstress: %ld wrong, %ld views in 10 seconds\n", Wrong, Views);
    printf("%s", Line); OutputDebugStringA(Line);
    ExitProcess(Wrong != 0);
}
