/* avxfault.c : do all YMM registers survive page faults, also ones that have to wait for the disk?
 * GPL-2.0-or-later. 0 wrong is good. Build with -mavx, 64-bit. avxfault64 [big file] */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <immintrin.h>
static LONG wrong, done;
static volatile LONG stop, spin;
static __thread int in[16][8];
/* fill ymm0-15, touch the page (write or read), store them all */
static void touch(volatile char *p, int write, int (*out)[8])
{
    __asm__ volatile(
        "vmovdqu 0(%0),%%ymm0\n\tvmovdqu 32(%0),%%ymm1\n\tvmovdqu 64(%0),%%ymm2\n\tvmovdqu 96(%0),%%ymm3\n\t"
        "vmovdqu 128(%0),%%ymm4\n\tvmovdqu 160(%0),%%ymm5\n\tvmovdqu 192(%0),%%ymm6\n\tvmovdqu 224(%0),%%ymm7\n\t"
        "vmovdqu 256(%0),%%ymm8\n\tvmovdqu 288(%0),%%ymm9\n\tvmovdqu 320(%0),%%ymm10\n\tvmovdqu 352(%0),%%ymm11\n\t"
        "vmovdqu 384(%0),%%ymm12\n\tvmovdqu 416(%0),%%ymm13\n\tvmovdqu 448(%0),%%ymm14\n\tvmovdqu 480(%0),%%ymm15\n\t"
        "movl $20000,%%eax\n3:\tsubl %4,%%eax\n\tjg 3b\n\ttestl %3,%3\n\tjz 1f\n\tmovb $1,(%2)\n\tjmp 2f\n1:\tmovb (%2),%%al\n2:\n\t"
        "vmovdqu %%ymm0,0(%1)\n\tvmovdqu %%ymm1,32(%1)\n\tvmovdqu %%ymm2,64(%1)\n\tvmovdqu %%ymm3,96(%1)\n\t"
        "vmovdqu %%ymm4,128(%1)\n\tvmovdqu %%ymm5,160(%1)\n\tvmovdqu %%ymm6,192(%1)\n\tvmovdqu %%ymm7,224(%1)\n\t"
        "vmovdqu %%ymm8,256(%1)\n\tvmovdqu %%ymm9,288(%1)\n\tvmovdqu %%ymm10,320(%1)\n\tvmovdqu %%ymm11,352(%1)\n\t"
        "vmovdqu %%ymm12,384(%1)\n\tvmovdqu %%ymm13,416(%1)\n\tvmovdqu %%ymm14,448(%1)\n\tvmovdqu %%ymm15,480(%1)\n\tvzeroupper"
        :: "r"(in), "r"(out), "r"(p), "r"(write), "r"(write == 0 && p[0] == 0 && spin ? 1 : 20000) : "rax", "memory", "cc", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6",
        "xmm7", "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
}
static void run(const char *what, volatile char *p, SIZE_T size, SIZE_T step, int write)
{
    int out[16][8];
    LONG bad = 0;
    for (SIZE_T o = 0; o < size; o += step)
    {
        touch(p + o, write, out);
        InterlockedIncrement(&done);
        if (memcmp(in, out, sizeof(in)))
        {
            if (++bad <= 2)
                for (int r = 0; r < 16; r++)
                    if (memcmp(in[r], out[r], 32)) printf("  WRONG %s: ymm%d is %08x %08x | %08x %08x\n", what, r, out[r][0], out[r][3], out[r][4], out[r][7]);
            InterlockedIncrement(&wrong);
        }
    }
    printf("%s: %ld wrong of %llu\n", what, bad, (unsigned long long)(size / step));
}
/* threads with their own numbers in all registers, while others switch, pause and look at them */
static DWORD WINAPI busy(void *p)
{
    int out[16][8], id = (int)(INT_PTR)p;
    static const volatile char quiet[1] = {0};
    for (int r = 0; r < 16; r++) for (int i = 0; i < 8; i++) in[r][i] = id << 24 | r << 8 | i;
    while (!stop)
    {
        touch((volatile char *)quiet, 0, out);
        InterlockedIncrement(&done);
        if (memcmp(in, out, sizeof(in)))
        {
            if (InterlockedIncrement(&wrong) <= 6)
                for (int r = 0; r < 16; r++)
                    if (memcmp(in[r], out[r], 32)) printf("  WRONG thread %d: ymm%d is %08x %08x | %08x %08x\n", id, r, out[r][0], out[r][3], out[r][4], out[r][7]);
        }
    }
    return 0;
}
static DWORD WINAPI noise(void *p) { while (!stop) { __asm__ volatile("vpcmpeqd %%xmm1,%%xmm1,%%xmm1\n\tvmovdqa %%xmm1,%%xmm4\n\tvmovdqa %%xmm1,%%xmm9":::"xmm1","xmm4","xmm9"); Sleep(0); } return 0; }
int main(int c, char **v)
{
    SIZE_T M = 16 << 20;
    setvbuf(stdout, 0, _IONBF, 0);
    for (int r = 0; r < 16; r++) for (int i = 0; i < 8; i++) in[r][i] = (r << 8 | i) + 0x11110000;
    for (int i = 0; i < 6; i++) CreateThread(0, 0, noise, 0, 0, 0);
    run("new memory, write", VirtualAlloc(0, M, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE), M, 4096, 1);
    run("new memory, read", VirtualAlloc(0, M, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE), M, 4096, 0);
    HANDLE s = CreateFileMappingA(INVALID_HANDLE_VALUE, 0, PAGE_READWRITE, 0, M, 0);
    run("shared memory, write", MapViewOfFile(s, FILE_MAP_WRITE, 0, 0, 0), M, 4096, 1);
    run("shared memory, second view, read", MapViewOfFile(s, FILE_MAP_READ, 0, 0, 0), M, 4096, 0);
    run("copy on write", MapViewOfFile(s, FILE_MAP_COPY, 0, 0, 0), M, 4096, 1);
    HANDLE f = CreateFileA(c > 1 ? v[1] : "C:\\Program Files (x86)\\Steam\\bin\\cef\\cef.win64\\libcef.dll", GENERIC_READ, 7, 0, OPEN_EXISTING, 0, 0);
    if (f != INVALID_HANDLE_VALUE)
    {
        DWORD size = GetFileSize(f, 0);
        HANDLE m = CreateFileMappingA(f, 0, PAGE_READONLY, 0, 0, 0);
        run("file from the disk, read", MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0), size & ~0xffff, 0x10000, 0);
    }
    spin = 1;
    HANDLE t[8];
    LONG before = wrong, first = done;
    for (int i = 0; i < 8; i++) t[i] = CreateThread(0, 0, busy, (void *)(INT_PTR)(i + 1), 0, 0);
    for (DWORD start = GetTickCount(), n = 0; GetTickCount() - start < 15000; n++)
    {
        CONTEXT k;
        k.ContextFlags = CONTEXT_FULL;
        SuspendThread(t[n % 8]);
        GetThreadContext(t[n % 8], &k);
        ResumeThread(t[n % 8]);
        if (!(n % 16)) Sleep(1);
    }
    printf("busy threads, paused and looked at: %ld wrong of %ld\n", wrong - before, done - first);
    stop = 1;
    printf("avxfault: %ld wrong, %ld touches\n", wrong, done);
    return wrong != 0;
}
