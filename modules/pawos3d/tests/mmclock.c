/* mmclock : timeGetTime must never go back, and must agree with GetTickCount. GPL-2.0-or-later, Rune Paw */
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
static int bad;static void ck(int ok,const char*t){char b[200];sprintf(b,"%-6s%s\n",ok?"ok":"WRONG",t);printf("%s",b);OutputDebugStringA(b);bad+=!ok;}
static volatile LONG back,far_,steps;static DWORD end;
static DWORD WINAPI w(void*p){DWORD l=timeGetTime();int i=0;while((LONG)(GetTickCount()-end)<0){DWORD n=timeGetTime(),g=GetTickCount();if((LONG)(n-l)<0)InterlockedIncrement(&back);if(n!=l)InterlockedIncrement(&steps);LONG d=(LONG)(n-g);if(d>40||d<-40)InterlockedIncrement(&far_);l=n;
 if(p&&!(++i%50)){timeBeginPeriod(1);Sleep(1);timeEndPeriod(1);}}return 0;}
int main(){HANDLE h[3];end=GetTickCount()+3000;for(int i=0;i<3;i++)h[i]=CreateThread(0,0,w,(void*)(ULONG_PTR)(i==0),0,0);WaitForMultipleObjects(3,h,1,20000);char b[120];
 ck(!back,"never goes back while the fine clock is switched on and off");ck(!far_,"stays with GetTickCount");timeBeginPeriod(1);DWORD a=timeGetTime(),n=0,l=a;while(timeGetTime()-a<500){DWORD t=timeGetTime();if(t!=l){n++;l=t;}}timeEndPeriod(1);ck(n>150,"has fine steps");
 sprintf(b,"mmclock: %d wrong, %ld times back, %ld times far off, %lu steps in half a second\n",bad,back,far_,n);printf("%s",b);OutputDebugStringA(b);ExitProcess(bad);}
