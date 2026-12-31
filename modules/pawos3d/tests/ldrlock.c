/* ldrlock : while another thread holds the loader lock, asking for a module that is already there must still work. GPL-2.0-or-later, Rune Paw */
#include <windows.h>
#include <stdio.h>
static int bad;static void ck(int ok,const char*t){char b[200];sprintf(b,"%-6s%s\n",ok?"ok":"WRONG",t);printf("%s",b);OutputDebugStringA(b);bad+=!ok;}
static HANDLE go,done;static HMODULE k;
static DWORD WINAPI hold(void*p){ULONG_PTR c;typedef LONG(NTAPI*L)(ULONG,ULONG*,ULONG_PTR*);typedef LONG(NTAPI*U)(ULONG,ULONG_PTR);HMODULE n=GetModuleHandleA("ntdll");L l=(L)(void*)GetProcAddress(n,"LdrLockLoaderLock");U u=(U)(void*)GetProcAddress(n,"LdrUnlockLoaderLock");
 l(0,NULL,&c);SetEvent(go);WaitForSingleObject(done,20000);u(0,c);return 0;}
static DWORD WINAPI a(void*p){return LoadLibraryA("kernel32.dll")==k;}
static DWORD WINAPI b(void*p){return GetProcAddress(k,"GetTickCount")!=0;}
static DWORD WINAPI c(void*p){return GetModuleHandleW(L"kernel32.dll")==k;}
static DWORD WINAPI d(void*p){return LoadLibraryExA("kernel32.dll",0,0x800)==k;}
static HANDLE H[4],G[4];static LPTHREAD_START_ROUTINE F[4]={a,b,c,d};static DWORD R[4];
static DWORD WINAPI run(void*p){int i=(int)(ULONG_PTR)p;WaitForSingleObject(go,20000);R[i]=F[i](0);SetEvent(G[i]);return 0;}
int main(){const char*t[]={"LoadLibrary","GetProcAddress","GetModuleHandle","LoadLibraryEx, system folder only"};k=GetModuleHandleA("kernel32");go=CreateEvent(0,1,0,0);done=CreateEvent(0,1,0,0);
 for(int i=0;i<4;i++){G[i]=CreateEvent(0,1,0,0);H[i]=CreateThread(0,0,run,(void*)(ULONG_PTR)i,0,0);}Sleep(500);HANDLE h=CreateThread(0,0,hold,0,0,0);
 int w[4];for(int i=0;i<4;i++)w[i]=WaitForSingleObject(G[i],2500)==0&&R[i];SetEvent(done);WaitForSingleObject(h,5000);
 for(int i=0;i<4;i++)ck(w[i],t[i]);ck(GetProcAddress(k,"NoSuchThing")==0&&GetLastError()==ERROR_PROC_NOT_FOUND,"a missing function is still missing");ck(GetProcAddress(k,"HeapAlloc")!=0,"a forwarded function is found");
 HMODULE m=LoadLibraryA("version.dll");ck(m&&GetProcAddress(m,"VerQueryValueA"),"another library loads");ck(m&&FreeLibrary(m)," and goes again");
 char s[60];sprintf(s,"ldrlock: %d wrong\n",bad);printf("%s",s);OutputDebugStringA(s);ExitProcess(bad);}
