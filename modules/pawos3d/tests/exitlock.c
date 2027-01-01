/* exitlock [N] : a DLL-like exit handler meets locks whose owners died with the process. Each case runs in a child;
 * it has to end by itself within 10 seconds, as on Windows. GPL-2.0-or-later, Rune Paw. */
#define _WIN32_WINNT 0x0602
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
static SRWLOCK S=SRWLOCK_INIT;static CONDITION_VARIABLE C=CONDITION_VARIABLE_INIT;static CRITICAL_SECTION K;static LONG A;static int N;static HANDLE R;
static BOOL(WINAPI*woa)(volatile void*,void*,SIZE_T,DWORD);static void(WINAPI*wake)(void*);
static const char*NAME[]={"lock held by a dead thread","shared lock held by a dead thread","wake dead sleepers","sleep forever","wait on an address forever","wake a dead address waiter","release a lock with a dead waiter","critical section of a dead thread","short sleep still times out"};
static DWORD WINAPI other(void*x){LONG z=0;switch(N){case 0:AcquireSRWLockExclusive(&S);break;case 1:AcquireSRWLockShared(&S);break;
 case 2:AcquireSRWLockExclusive(&S);SetEvent(R);SleepConditionVariableSRW(&C,&S,INFINITE,0);break;case 5:SetEvent(R);woa(&A,&z,4,INFINITE);break;
 case 6:SetEvent(R);AcquireSRWLockExclusive(&S);break;case 7:EnterCriticalSection(&K);break;}SetEvent(R);Sleep(INFINITE);return 0;}
/* runs at DLL_PROCESS_DETACH time, when all other threads are gone */
static void NTAPI tls(void*h,DWORD why,void*r){LONG z=0;if(why!=DLL_PROCESS_DETACH||!R)return;switch(N){case 0:case 1:AcquireSRWLockExclusive(&S);break;case 2:WakeAllConditionVariable(&C);break;
 case 3:AcquireSRWLockExclusive(&S);SleepConditionVariableSRW(&C,&S,INFINITE,0);break;case 4:woa(&A,&z,4,INFINITE);break;case 5:wake(&A);break;case 6:ReleaseSRWLockExclusive(&S);break;case 7:EnterCriticalSection(&K);break;
 case 8:AcquireSRWLockExclusive(&S);if(SleepConditionVariableSRW(&C,&S,50,0)||GetLastError()!=ERROR_TIMEOUT)TerminateProcess(GetCurrentProcess(),99);break;}}
#ifdef _WIN64
__attribute__((section(".CRT$XLY"),used)) PIMAGE_TLS_CALLBACK cb=(PIMAGE_TLS_CALLBACK)tls;
#else
__attribute__((section(".CRT$XLY"),used)) PIMAGE_TLS_CALLBACK cb=(PIMAGE_TLS_CALLBACK)tls;
#endif
int main(int ac,char**av){int i,bad=0;if(ac>1){HMODULE m=GetModuleHandleA("kernelbase.dll");N=atoi(av[1]);if(m){woa=(void*)GetProcAddress(m,"WaitOnAddress");wake=(void*)GetProcAddress(m,"WakeByAddressAll");}
  if(!woa&&(m=LoadLibraryA("api-ms-win-core-synch-l1-2-0.dll"))){woa=(void*)GetProcAddress(m,"WaitOnAddress");wake=(void*)GetProcAddress(m,"WakeByAddressAll");}if((N==4||N==5)&&!(woa&&wake))return 98;
  InitializeCriticalSection(&K);R=CreateEventA(0,0,0,0);if(N==6)AcquireSRWLockExclusive(&S);CreateThread(0,0,other,0,0,0);WaitForSingleObject(R,5000);Sleep(300);ExitProcess(0);}
 for(i=0;i<9;i++){char c[400];STARTUPINFOA s={sizeof s};PROCESS_INFORMATION p;DWORD e=0;GetModuleFileNameA(0,c+1,300);c[0]='"';sprintf(c+strlen(c),"\" %d",i);if(!CreateProcessA(0,c,0,0,0,0,0,0,&s,&p)){printf("no child %lu\n",GetLastError());return 1;}
  if(WaitForSingleObject(p.hProcess,10000)){TerminateProcess(p.hProcess,1);bad++;printf("WRONG  %s: hangs\n",NAME[i]);}else{GetExitCodeProcess(p.hProcess,&e);if(e==98||e==99)bad++;printf("%s  %s: ends, code %lx\n",e==98||e==99?"WRONG":"ok   ",NAME[i],e);}fflush(stdout);}
 printf("exitlock: %d wrong\n",bad);return bad;}
