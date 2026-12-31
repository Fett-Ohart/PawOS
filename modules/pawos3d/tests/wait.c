/* PawOS check: WaitOnAddress and WakeByAddress. GPL-2.0-or-later, Rune Paw. */
#include "common.h"
typedef BOOL(WINAPI*W)(volatile void*,void*,SIZE_T,DWORD);typedef void(WINAPI*K)(void*);
static W w;static K one,all;static volatile LONG turn,go,woken,bad;static volatile LONG64 wide;
static DWORD WINAPI pp(void*a){LONG me=(LONG)(LONG_PTR)a,i;for(i=0;i<20000;i++){LONG o=!me;while(turn!=me)w(&turn,&o,4,INFINITE);turn=!me;one((void*)&turn);}return 0;}
static DWORD WINAPI crowd(void*a){LONG z=0;while(!go)if(!w(&go,&z,4,15000)){InterlockedIncrement(&bad);return 1;}InterlockedIncrement(&woken);return 0;}
static DWORD WINAPI race(void*a){LONG i,v;for(i=0;i<300;i++){v=turn;w(&turn,&v,4,i%3);InterlockedIncrement(&turn);all((void*)&turn);}return 0;}
int main(void){HMODULE k=LoadLibraryA("kernel32.dll");HANDLE h[16];int i,f=0;w=(W)GetProcAddress(k,"WaitOnAddress");one=(K)GetProcAddress(k,"WakeByAddressSingle");all=(K)GetProcAddress(k,"WakeByAddressAll");
 if(!w){k=LoadLibraryA("kernelbase.dll");w=(W)GetProcAddress(k,"WaitOnAddress");one=(K)GetProcAddress(k,"WakeByAddressSingle");all=(K)GetProcAddress(k,"WakeByAddressAll");}
 if(!w||!one||!all){say("waitcheck: functions missing");return 1;}
#define C(n,x) do{int r_=(x);say("%s %s",r_?"right":"WRONG",n);f+=!r_;}while(0)
 LONG v=5,c=6;LONG64 c8=0;SetLastError(0);C("different value returns at once",w(&v,&c,4,INFINITE));c=5;double t=now();C("same value times out",!w(&v,&c,4,200)&&GetLastError()==ERROR_TIMEOUT);t=now()-t;C("timeout takes its time",t>.15&&t<3);
 C("wrong size refused",!w(&v,&c,3,0)&&GetLastError()==ERROR_INVALID_PARAMETER);C("8 bytes",!w(&wide,&c8,8,1));
 t=now();for(i=0;i<2;i++)h[i]=CreateThread(0,0,pp,(void*)(LONG_PTR)i,0,0);C("40000 hand-overs between two threads",WaitForMultipleObjects(2,h,TRUE,60000)==WAIT_OBJECT_0);say("  took %.0f ms",(now()-t)*1000);
 for(i=0;i<16;i++)h[i]=CreateThread(0,0,crowd,0,0,0);Sleep(500);go=1;all((void*)&go);C("16 sleepers all wake",WaitForMultipleObjects(16,h,TRUE,20000)==WAIT_OBJECT_0&&woken==16&&!bad);
 turn=0;t=now();for(i=0;i<8;i++)h[i]=CreateThread(0,0,race,0,0,0);C("8 threads racing wakes against timeouts",WaitForMultipleObjects(8,h,TRUE,90000)==WAIT_OBJECT_0&&turn==2400);say("  counted %ld of 2400 in %.1f s",turn,now()-t);
 say("waitcheck: %d wrong",f);return f;}
