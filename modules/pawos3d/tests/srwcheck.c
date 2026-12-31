/* srwcheck : slim locks, mainly the "try" kinds that V8 uses. GPL-2.0-or-later, Rune Paw */
#include <windows.h>
#include <stdio.h>
static int bad;static void ck(int ok,const char*t){char b[200];sprintf(b,"%-6s%s\n",ok?"ok":"WRONG",t);printf("%s",b);OutputDebugStringA(b);bad+=!ok;}
static SRWLOCK l=SRWLOCK_INIT;static volatile LONG r,w,err,got;static DWORD end;
static DWORD WINAPI tryx(void*p){if(!TryAcquireSRWLockExclusive(&l))return 0;ReleaseSRWLockExclusive(&l);return 1;}
static DWORD WINAPI trys(void*p){if(!TryAcquireSRWLockShared(&l))return 0;ReleaseSRWLockShared(&l);return 1;}
static int on(LPTHREAD_START_ROUTINE f){DWORD c=9;HANDLE h=CreateThread(0,0,f,0,0,0);if(WaitForSingleObject(h,3000))return 2;GetExitCodeThread(h,&c);return c;}
static DWORD WINAPI mix(void*p){unsigned s=(unsigned)(ULONG_PTR)p*7919+1;while(GetTickCount()<end){s=s*1103515245+12345;int k=(s>>16)&3;
 if(k<2){if(k)AcquireSRWLockShared(&l);else if(!TryAcquireSRWLockShared(&l))continue;InterlockedIncrement(&r);if(w)InterlockedIncrement(&err);if(!(s&0x700000))Sleep(0);InterlockedDecrement(&r);ReleaseSRWLockShared(&l);}
 else{if(k==2)AcquireSRWLockExclusive(&l);else if(!TryAcquireSRWLockExclusive(&l))continue;if(InterlockedIncrement(&w)!=1||r)InterlockedIncrement(&err);if(!(s&0x700000))Sleep(0);InterlockedDecrement(&w);ReleaseSRWLockExclusive(&l);}InterlockedIncrement(&got);}return 0;}
int main(){ck(TryAcquireSRWLockShared(&l),"try shared on a free lock");ck(on(tryx)==0," nobody gets it alone");ck(on(trys)==1," another may share");ReleaseSRWLockShared(&l);ck(!l.Ptr," free again");
 l.Ptr=0;ck(on(tryx)==1," and can be taken alone");AcquireSRWLockExclusive(&l);void*v=l.Ptr;ck(on(trys)==0,"try shared while taken alone");ck(l.Ptr==v," changes nothing");l.Ptr=v;ReleaseSRWLockExclusive(&l);ck(!l.Ptr," free again");l.Ptr=0;
 HANDLE h[6];end=GetTickCount()+4000;for(int i=0;i<6;i++)h[i]=CreateThread(0,0,mix,(void*)(ULONG_PTR)(i+1),0,0);ck(!WaitForMultipleObjects(6,h,1,12000),"6 threads for 4 seconds, all end");ck(!err," never two owners at once");ck(!l.Ptr," free at the end");
 char b[80];sprintf(b,"srwcheck: %d wrong, %ld turns\n",bad,got);printf("%s",b);OutputDebugStringA(b);ExitProcess(bad);}
