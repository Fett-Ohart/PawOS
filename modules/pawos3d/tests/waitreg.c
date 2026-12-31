/* waitreg : RegisterWaitForSingleObject and the ways to cancel it. Chromium waits for the event it gives to UnregisterWaitEx.
 * GPL-2.0-or-later, Rune Paw */
#include <windows.h>
#include <stdio.h>
static int bad;static volatile LONG n;static HANDLE hold,in;static HANDLE volatile w;
static void ck(int ok,const char*t){char b[200];sprintf(b,"%-6s%s (error %lu)\n",ok?"ok":"WRONG",t,GetLastError());printf("%s",b);OutputDebugStringA(b);bad+=!ok;}
static void CALLBACK quick(void*c,BOOLEAN t){InterlockedIncrement(&n);}
static void CALLBACK slow(void*c,BOOLEAN t){SetEvent(in);WaitForSingleObject(hold,5000);InterlockedIncrement(&n);}
static void CALLBACK self(void*c,BOOLEAN t){WaitForSingleObject(hold,5000);SetLastError(0);ck(UnregisterWaitEx(w,c),"cancel from inside the callback");InterlockedIncrement(&n);}
#define SET(e) (WaitForSingleObject(e,2000)==WAIT_OBJECT_0)
#define IS(e) (WaitForSingleObject(e,0)==WAIT_OBJECT_0)
static DWORD WINAPI rel(void*p){Sleep(300);SetEvent(hold);return 0;}
int main(){HANDLE o=CreateEvent(0,1,0,0),d=CreateEvent(0,1,0,0),x;in=CreateEvent(0,1,0,0);hold=CreateEvent(0,1,0,0);BOOL r;
 ck(RegisterWaitForSingleObject(&x,o,quick,0,INFINITE,WT_EXECUTEINWAITTHREAD|WT_EXECUTEONLYONCE),"register");
 r=UnregisterWaitEx(x,d);ck(r||GetLastError()==ERROR_IO_PENDING,"cancel before anything happened");ck(SET(d)," event set");ck(n==0," no callback");
 ResetEvent(d);SetEvent(o);RegisterWaitForSingleObject(&x,o,quick,0,INFINITE,WT_EXECUTEINWAITTHREAD|WT_EXECUTEONLYONCE);Sleep(300);ck(n==1,"callback ran once");
 r=UnregisterWaitEx(x,d);ck(r||GetLastError()==ERROR_IO_PENDING,"cancel after it ran");ck(SET(d)," event set");
 n=0;ResetEvent(d);RegisterWaitForSingleObject(&x,o,slow,0,INFINITE,WT_EXECUTEONLYONCE);SET(in);SetLastError(0);r=UnregisterWaitEx(x,d);
 ck(!r&&GetLastError()==ERROR_IO_PENDING,"cancel while it runs");ck(!IS(d)," event not set yet");SetEvent(hold);ck(SET(d)&&n==1," event set when it ends");
 n=0;ResetEvent(hold);ResetEvent(in);RegisterWaitForSingleObject(&x,o,slow,0,INFINITE,WT_EXECUTEONLYONCE);SET(in);CreateThread(0,0,rel,0,0,0);r=UnregisterWaitEx(x,INVALID_HANDLE_VALUE);ck(r&&n==1,"cancel and wait for its end");
 RegisterWaitForSingleObject(&x,in,quick,0,INFINITE,WT_EXECUTEONLYONCE);Sleep(200);ck(UnregisterWaitEx(x,INVALID_HANDLE_VALUE),"the same with nothing running");
 n=0;ResetEvent(hold);ResetEvent(d);RegisterWaitForSingleObject((HANDLE*)&w,o,self,d,INFINITE,WT_EXECUTEONLYONCE);SetEvent(hold);ck(SET(d)," event set after it");
 n=0;for(int i=0;i<400;i++){HANDLE a=CreateEvent(0,1,0,0),e=CreateEvent(0,1,0,0);RegisterWaitForSingleObject(&x,a,quick,0,INFINITE,WT_EXECUTEONLYONCE);SetEvent(a);UnregisterWaitEx(x,e);if(!SET(e))n+=100000;CloseHandle(a);CloseHandle(e);}
 ck(n<=400,"400 quick ones, all events set");printf("%d wrong\n",bad);char b[40];sprintf(b,"waitreg: %d wrong\n",bad);OutputDebugStringA(b);return bad;}
