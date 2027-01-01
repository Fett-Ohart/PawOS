/* avxcheck.c : do the upper halves of the YMM registers survive thread switches, pauses and exceptions?
 * GPL-2.0-or-later. 0 wrong is good. Build with -mavx. */
#include <windows.h>
#include <stdio.h>
#include <intrin.h>
#include <immintrin.h>
static volatile LONG wrong, stop, rounds;
static int has;
static unsigned long long xcr0(void){unsigned a,d;__asm__ volatile("xgetbv":"=a"(a),"=d"(d):"c"(0));return a|((unsigned long long)d<<32);}
#ifdef _WIN64
#define HI "15"
#define CL "xmm15"
#else
#define HI "7"
#define CL "xmm7"
#endif
#define KEEP(what,op) do{ __m256i in=_mm256_set1_epi32(id*0x01010101+r),out; \
  __asm__ volatile("vmovdqa %1,%%ymm6\n\tvmovdqa %1,%%ymm" HI:"=m"(out):"m"(in):"xmm6",CL); op; \
  __m256i a,b; __asm__ volatile("vmovdqa %%ymm6,%0\n\tvmovdqa %%ymm" HI ",%1":"=m"(a),"=m"(b)::"memory"); \
  if(memcmp(&a,&in,32)||memcmp(&b,&in,32)){ if(InterlockedIncrement(&wrong)<=8){int*x=(int*)&a;printf("  WRONG %s: thread %d low %08x high %08x, should be %08x\n",what,id,x[0],x[7],((int*)&in)[0]);} } }while(0)
static LONG CALLBACK veh(EXCEPTION_POINTERS*e){
  if(e->ExceptionRecord->ExceptionCode!=EXCEPTION_BREAKPOINT)return EXCEPTION_CONTINUE_SEARCH;
  __asm__ volatile("vpcmpeqd %%xmm6,%%xmm6,%%xmm6":::"memory");   /* clears the upper half: must be put back */
#ifdef _WIN64
  if(e->ExceptionRecord->ExceptionCode==EXCEPTION_BREAKPOINT)e->ContextRecord->Rip++;
#else
  if(e->ExceptionRecord->ExceptionCode==EXCEPTION_BREAKPOINT)e->ContextRecord->Eip++;
#endif
  return EXCEPTION_CONTINUE_EXECUTION;}
#define SPIN __asm__ volatile("movl $400000,%%ecx\n1:\tdecl %%ecx\n\tjnz 1b":::"ecx","cc")
static DWORD WINAPI th(void*p){int id=(int)(INT_PTR)p;for(int r=0;!stop;r++){
  KEEP("busy",SPIN);if(!(r&7))Sleep(1); /* calls may drop the upper halves, so only test between calls */
  InterlockedIncrement(&rounds);}return 0;}
static DWORD WINAPI bg(void*p){(void)p;/* uses only SSE, as most programs do */ while(!stop){__asm__ volatile("pcmpeqd %%xmm6,%%xmm6\n\tpcmpeqd %%xmm" HI ",%%xmm" HI:::"xmm6",CL);Sleep(0);}return 0;}
static __attribute__((noinline)) int check(void){setvbuf(stdout,0,_IONBF,0);int c[4];__cpuid(c,1);int os=(c[2]>>27)&1,avx=(c[2]>>28)&1,x=(c[2]>>26)&1;int c7[4];__cpuidex(c7,7,0);
  unsigned long long m=os?xcr0():0;
  printf("processor: xsave %d, system uses it %d, avx %d, avx2 %d, fma %d, xcr0 %llx, windows says avx %d avx2 %d\n",x,os,avx,(c7[1]>>5)&1,(c[2]>>12)&1,m,IsProcessorFeaturePresent(39),IsProcessorFeaturePresent(40));
  DWORD64(WINAPI*gx)(void)=(void*)GetProcAddress(GetModuleHandleA("kernel32"),"GetEnabledXStateFeatures");printf("GetEnabledXStateFeatures: %llx\n",gx?gx():0);
  has=os&&avx&&(m&6)==6; if(!has){printf("avxcheck: no AVX here, nothing to test\n");return 0;}
  AddVectoredExceptionHandler(1,veh);HANDLE h[24];int n=0;
  for(int i=0;i<12;i++)h[n++]=CreateThread(0,0,th,(void*)(INT_PTR)(i+1),0,0);
  for(int i=0;i<2;i++)h[n++]=CreateThread(0,0,bg,0,0,0);
  DWORD t=GetTickCount();int id=77,r=0,s=0;
  while(GetTickCount()-t<8000){r++;KEEP("breakpoint",__asm__ volatile("int3"));
    CONTEXT k;memset(&k,0,sizeof k);k.ContextFlags=CONTEXT_FULL;SuspendThread(h[r%12]);if(GetThreadContext(h[r%12],&k)&&(r&1)){s++;SetThreadContext(h[r%12],&k);}ResumeThread(h[r%12]);Sleep(1);}
  stop=1;WaitForMultipleObjects(n,h,TRUE,20000);printf("avxcheck: %ld wrong, %ld rounds, %d exceptions, %d registers written back\n",wrong,rounds,r,s);return wrong!=0;}
/* without AVX the compiler's own AVX instructions in check() would crash, so look first */
__attribute__((target("no-avx"))) int main(void){unsigned a=1,b,c=0,d;__asm__("cpuid":"+a"(a),"=b"(b),"+c"(c),"=d"(d));if(!((c>>27)&(c>>28)&1)){printf("avxcheck: no AVX here, nothing to test\n");return 0;}return check();}
