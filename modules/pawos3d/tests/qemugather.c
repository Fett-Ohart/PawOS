/* qemugather.c : shows a bug of QEMU 8.2.2 (fixed in 11.2.0) without PawOS. AVX2's gather with its index in YMM4 reads the wrong places,
 * because the emulator takes index register 4 for "no index". The three lines must be the same. GPL-2.0-or-later, Rune Paw
 * gcc -O1 -static -mavx2 qemugather.c -o g ; ./g ; qemu-x86_64 -cpu max ./g */
#include <stdio.h>
#define T(R) { int i[8], o[8] = {0}; for (int k = 0; k < 8; k++) i[k] = k * 4; \
    __asm__ volatile("vmovdqu (%0),%%ymm" R "\n vpcmpeqd %%ymm0,%%ymm0,%%ymm0\n vpgatherdd %%ymm0,(%1,%%ymm" R ",1),%%ymm1\n vmovdqu %%ymm1,(%2)\n vzeroupper" \
        :: "r"(i), "r"(t), "r"(o) : "memory", "xmm0", "xmm1", "xmm" R); \
    printf("index ymm" R ":"); for (int k = 0; k < 8; k++) printf(" %d", o[k]); puts(""); fflush(stdout); }
int main(void) { static int t[64]; for (int k = 0; k < 64; k++) t[k] = k + 1; T("2") T("5") T("4") return 0; }
