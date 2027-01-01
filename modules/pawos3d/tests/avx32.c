/* avx32.c : do YMM0-7 of a 32-bit program survive page faults, system calls, paused threads and handled exceptions? 0 wrong is good.
 * GPL-2.0-or-later, Rune Paw. i686-w64-mingw32-gcc -O2 -s -static -mstackrealign avx32.c */
#include <windows.h>
#include <stdio.h>
#include <string.h>
static LONG wrong[6],done[6];static volatile LONG stop;
static LONG CALLBACK veh(EXCEPTION_POINTERS*e){if(e->ExceptionRecord->ExceptionCode!=0xC0000005)return 0;DWORD o;VirtualProtect((void*)(e->ExceptionRecord->ExceptionInformation[1]&~4095),4096,PAGE_READWRITE,&o);return EXCEPTION_CONTINUE_EXECUTION;}
#define LD "vmovdqu (%0),%%ymm0\n vmovdqu 32(%0),%%ymm1\n vmovdqu 64(%0),%%ymm2\n vmovdqu 96(%0),%%ymm3\n vmovdqu 128(%0),%%ymm4\n vmovdqu 160(%0),%%ymm5\n vmovdqu 192(%0),%%ymm6\n vmovdqu 224(%0),%%ymm7\n"
#define ST "vmovdqu %%ymm0,(%1)\n vmovdqu %%ymm1,32(%1)\n vmovdqu %%ymm2,64(%1)\n vmovdqu %%ymm3,96(%1)\n vmovdqu %%ymm4,128(%1)\n vmovdqu %%ymm5,160(%1)\n vmovdqu %%ymm6,192(%1)\n vmovdqu %%ymm7,224(%1)\n vzeroupper"
static void round_(int k,DWORD seed,char*page){DWORD a[64],b[64];for(int i=0;i<64;i++)a[i]=seed=seed*1664525+1013904223;
 if(k<2)__asm__ volatile(LD "movb $1,(%2)\n" ST::"r"(a),"r"(b),"r"(page):"memory");
 else __asm__ volatile(LD "movl $300000,%%eax\n1: dec %%eax\n jnz 1b\n" ST::"r"(a),"r"(b):"eax","memory");
 InterlockedIncrement(&done[k]);if(memcmp(a,b,256)&&InterlockedIncrement(&wrong[k])<4){printf("kind %d:",k);for(int i=0;i<64;i++)if(a[i]!=b[i]){printf(" ymm%d.%d %08lx not %08lx",i/8,i%8,b[i],a[i]);break;}puts("");}}
static DWORD WINAPI busy(void*p){DWORD s=(DWORD)(ULONG_PTR)p;while(!stop)round_(2,s+=77,0);return 0;}
static DWORD WINAPI faults(void*p){DWORD s=(DWORD)(ULONG_PTR)p;while(!stop){char*m=VirtualAlloc(0,64*4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);for(int i=0;i<64;i++)round_(0,s+=99,m+i*4096);DWORD o;VirtualProtect(m,64*4096,PAGE_READONLY,&o);for(int i=0;i<64;i++)round_(1,s+=99,m+i*4096);VirtualFree(m,0,MEM_RELEASE);}return 0;}
int main(void){AddVectoredExceptionHandler(1,veh);HANDLE t[6];for(int i=0;i<4;i++)t[i]=CreateThread(0,0,busy,(void*)(ULONG_PTR)(i*1000+1),0,0);for(int i=4;i<6;i++)t[i]=CreateThread(0,0,faults,(void*)(ULONG_PTR)(i*1000+1),0,0);
 DWORD t0=GetTickCount(),n=0,bad=0;while(GetTickCount()-t0<20000){HANDLE h=t[n++&3];SuspendThread(h);CONTEXT c;c.ContextFlags=CONTEXT_FULL|CONTEXT_FLOATING_POINT|CONTEXT_EXTENDED_REGISTERS;if(!GetThreadContext(h,&c)||((n&4)&&!SetThreadContext(h,&c)))bad++;ResumeThread(h);Sleep(1);}
 stop=1;WaitForMultipleObjects(6,t,1,10000);static const char*k[]={"new pages","handled exceptions","paused or switched threads"};for(int i=0;i<3;i++)printf("%-28s %ld rounds, %ld wrong\n",k[i],done[i],wrong[i]);printf("pauses %lu, failed %lu\n",n,bad);return 0;}
