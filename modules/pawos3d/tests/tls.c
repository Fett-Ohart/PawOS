/* PawOS check: thread local variables of DLLs that come later. GPL-2.0-or-later, Rune Paw. */
#include "common.h"
#define N 40
typedef LONG*(*P)(void);typedef LONG(*S)(void);static P a[N],b[N];static HANDLE go[2],done[4],leave;static volatile LONG bad;
static void look(LONG me,int from,int to){int i,k;for(i=from;i<to;i++){if(*a[i]()!=1234||*b[i]()!=5678||((ULONG_PTR)a[i]()&15))InterlockedIncrement(&bad);*a[i]()=me+i;*b[i]()=-me-i;}
 for(k=0;k<50;k++){for(i=from;i<to;i++)if(*a[i]()!=me+i||*b[i]()!=-me-i)InterlockedIncrement(&bad);Sleep(0);}
 for(i=from;i<to;i++){*a[i]()=1234;*b[i]()=5678;}}
static DWORD WINAPI early(void*p){LONG me=(LONG)(LONG_PTR)p;WaitForSingleObject(go[0],INFINITE);look(me*1000,0,N);SetEvent(done[me-1]);WaitForSingleObject(go[1],INFINITE);look(me*1000,0,N);return 0;}
static DWORD WINAPI late(void*p){look((LONG)(LONG_PTR)p*1000,0,N);return 0;}
static DWORD WINAPI victim(void*p){WaitForSingleObject(leave,INFINITE);return 0;}
int main(void){HANDLE h[8];HMODULE m[N];char n[40];int i,r,f=0;AddVectoredExceptionHandler(1,crash);for(i=0;i<2;i++)go[i]=CreateEventA(0,1,0,0);leave=CreateEventA(0,1,0,0);
#define C(n,x) do{int r_=(x);say("%s %s",r_?"right":"WRONG",n);f+=!r_;}while(0)
 for(i=0;i<4;i++){done[i]=CreateEventA(0,1,0,0);h[i]=CreateThread(0,0,early,(void*)(LONG_PTR)(i+1),0,0);}
 HANDLE v=CreateThread(0,0,victim,0,0,0);Sleep(200);TerminateThread(v,0);WaitForSingleObject(v,5000);
 for(i=0;i<N;i++){sprintf(n,"tls\\t%d.dll",i);m[i]=LoadLibraryA(n);if(!m[i]){say("no %s, error %lu",n,GetLastError());return 1;}a[i]=(P)GetProcAddress(m[i],"a");b[i]=(P)GetProcAddress(m[i],"b");if(((S)GetProcAddress(m[i],"seen"))()!=1234)bad++;}
 C("40 DLLs loaded, each sees its variables in DllMain",!bad);look(9000,0,N);C("the thread that loaded them",!bad);
 SetEvent(go[0]);WaitForMultipleObjects(4,done,TRUE,60000);C("four threads that were there before",!bad);
 for(i=4;i<8;i++)h[i]=CreateThread(0,0,late,(void*)(LONG_PTR)(i+1),0,0);WaitForMultipleObjects(4,h+4,TRUE,60000);C("four threads that came after",!bad);
 for(r=0;r<20;r++)for(i=3;i<N;i+=7){FreeLibrary(m[i]);sprintf(n,"tls\\t%d.dll",i);m[i]=LoadLibraryA(n);a[i]=(P)GetProcAddress(m[i],"a");b[i]=(P)GetProcAddress(m[i],"b");}
 look(7000,0,N);C("unloaded and loaded again 20 times",!bad);SetEvent(go[1]);C("old threads after that, and they end",WaitForMultipleObjects(4,h,TRUE,60000)==WAIT_OBJECT_0&&!bad);
 for(i=0;i<N;i++)FreeLibrary(m[i]);C("all unloaded",!GetModuleHandleA("t0.dll"));say("tlscheck: %d wrong",f);return f;}
