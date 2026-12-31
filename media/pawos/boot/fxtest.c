/* Plays the boot animation on a normal computer and writes raw frames, to look at it without starting PawOS.
 * gcc -O2 -w -o fxtest fxtest.c && ./fxtest ../../../ntoskrnl/inbv/resources/bootfx.bin 1920 1080 ms ms ... > frames.bgra */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
typedef unsigned char UCHAR, *PUCHAR, BOOLEAN; typedef short SHORT, *PSHORT; typedef unsigned short USHORT; typedef int LONG, *PLONG;
typedef unsigned int ULONG, *PULONG; typedef long long LONGLONG; typedef unsigned long long ULONGLONG; typedef void VOID, *PVOID;
#define TRUE 1
#define FALSE 0
#define max(a, b) ((a) > (b) ? (a) : (b))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define RTL_NUMBER_OF(a) (sizeof(a) / sizeof(a[0]))
#define ExAllocatePoolWithTag(t, s, g) malloc(s)
#define ExFreePoolWithTag(p, g) free(p)
#define RtlZeroMemory(p, s) memset(p, 0, s)
#define RtlFillMemory(p, s, v) memset(p, v, s)
#define FX_TEST
#include "../../../ntoskrnl/inbv/bootfx.c"
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double stop;
static BOOLEAN going(VOID) { return now() < stop; }
int main(int n, char** a)
{
    int w = atoi(a[2]), h = atoi(a[3]), next = 4, t, end = 0, frames = 0;
    double worst = 0, sum = 0, s;
    UCHAR* data = malloc(FxDataSize());
    ULONG* screen = calloc(w * h, 4);
    FILE* f = fopen(a[1], "rb");
    fread(data, 1, FxDataSize(), f);
    s = now();
    struct _FX_CONTEXT* fx = FxCreate(screen, w, h, w * 4, data, getenv("HAT") != NULL);
    fprintf(stderr, "setup %.1f ms\n", now() - s);
    for (t = 0; next < n; t += 33)
    {
        int lit = min(16, max(0, (t - 800) * 16 / 8500));
        if (!end && lit == 16 && FxReady(fx, t)) end = t;
        s = now(); stop = s + 6;
        BOOLEAN more = FxFrame(fx, t, lit, end, going);
        s = now() - s; sum += s; frames++; worst = max(worst, s);
        while (next < n && t >= atoi(a[next])) { fwrite(screen, 4, w * h, stdout); next++; }
        if (!more) break;
    }
    fprintf(stderr, "%d frames, average %.1f ms, worst %.1f ms\n", frames, sum / frames, worst);
    return 0;
}
