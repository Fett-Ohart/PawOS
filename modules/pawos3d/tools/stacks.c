/* stacks NAME.exe|PID [DEPTH] : for every thread of every process with that name, where it stands and which calls led there
 * (guessed from its stack: every value that points just behind a call instruction). Goes to the console and the debug log.
 * GPL-2.0-or-later, Rune Paw. Build: x86_64-w64-mingw32-gcc -O2 -s -static stacks.c -o stacks.exe -lpsapi */
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <stdio.h>
static void say(const char *f, ...){char b[600];va_list a;va_start(a,f);vsnprintf(b,sizeof b-2,f,a);va_end(a);strcat(b,"\n");OutputDebugStringA(b);printf("%s",b);}
static struct{ULONGLONG b,e;char n[40];}M[400];static int nm;
static HANDLE P;
static int in(ULONGLONG a){for(int i=0;i<nm;i++)if(a>=M[i].b&&a<M[i].e)return i;return -1;}
static int call(ULONGLONG a){BYTE c[8];SIZE_T r;if(!ReadProcessMemory(P,(void*)(a-7),c,7,&r))return 0;return c[2]==0xE8||(c[1]==0xFF&&c[2]==0x15)||(c[5]==0xFF&&(c[6]&0xF8)==0xD0)||(c[4]==0xFF&&(c[5]&0x38)==0x10)||(c[1]==0xFF&&(c[2]&0xF8)==0x90)||(c[4]==0x41&&c[5]==0xFF&&(c[6]&0xF8)==0xD0)||(c[0]==0xFF&&c[1]==0x94)||(c[5]==0x0F&&c[6]==0x05)||(c[3]==0xFF&&c[4]==0x54);}
int main(int c,char**v){int depth=c>2?atoi(v[2]):22;DWORD want=atoi(v[1]);HANDLE s=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0),s2=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);if(s==INVALID_HANDLE_VALUE||s2==INVALID_HANDLE_VALUE)say("## no snapshot %lu",GetLastError());PROCESSENTRY32 p={sizeof p};
 for(BOOL k=Process32First(s,&p);k;k=Process32Next(s,&p)){if(want?p.th32ProcessID!=want:_strnicmp(p.szExeFile,v[1],strlen(v[1]))!=0)continue;
  P=OpenProcess(PROCESS_ALL_ACCESS,0,p.th32ProcessID);if(!P){say("## %s %lu: no access (%lu)",p.szExeFile,p.th32ProcessID,GetLastError());continue;}
  HMODULE h[400];DWORD n=0;nm=0;EnumProcessModules(P,h,sizeof h,&n);for(DWORD i=0;i<n/sizeof*h&&i<400;i++){MODULEINFO x;if(!GetModuleInformation(P,h[i],&x,sizeof x))continue;M[nm].b=(ULONGLONG)x.lpBaseOfDll;M[nm].e=M[nm].b+x.SizeOfImage;GetModuleBaseNameA(P,h[i],M[nm].n,40);nm++;}
  say("## %s pid %lu parent %lu, %d modules",p.szExeFile,p.th32ProcessID,p.th32ParentProcessID,nm);
  THREADENTRY32 t={sizeof t};for(BOOL q=Thread32First(s2,&t);q;q=Thread32Next(s2,&t)){if(t.th32OwnerProcessID!=p.th32ProcessID)continue;HANDLE T=OpenThread(THREAD_ALL_ACCESS,0,t.th32ThreadID);if(!T)continue;
   CONTEXT __attribute__((aligned(16))) x;x.ContextFlags=CONTEXT_FULL;SuspendThread(T);if(!GetThreadContext(T,&x)){ResumeThread(T);say(" thread %lu: no context %lu",t.th32ThreadID,GetLastError());continue;}
   static ULONGLONG st[4096];SIZE_T r=0;DWORD z=sizeof st;while(z>=4096&&!ReadProcessMemory(P,(void*)(x.Rsp&~7ull),st,z-(x.Rsp&0xff8),&r))z-=4096;ResumeThread(T);int i=in(x.Rip);
   say(" thread %lu: rip %s+%llx  rax %llx rcx %llx rdx %llx r8 %llx r9 %llx r10 %llx",t.th32ThreadID,i<0?"?":M[i].n,i<0?x.Rip:x.Rip-M[i].b,x.Rax,x.Rcx,x.Rdx,x.R8,x.R9,x.R10);
   char l[600]="";int d=0;for(SIZE_T k2=0;k2<r/8&&d<depth;k2++){i=in(st[k2]);if(i<0||!call(st[k2]))continue;char o[70];sprintf(o," %s+%llx",M[i].n,st[k2]-M[i].b);if(strlen(l)+strlen(o)>380){say("     %s",l);l[0]=0;}strcat(l,o);d++;}if(l[0])say("     %s",l);CloseHandle(T);}
  CloseHandle(P);}
 return 0;}
