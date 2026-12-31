/* patchchild : patch a system call stub in a sleeping child the way Chromium does (write-copy, write, old rights back), then wake it.
 * GPL-2.0-or-later, Rune Paw */
#include <windows.h>
#include <stdio.h>
static int bad;
static void ck(int ok,const char*t,DWORD v){char b[200];sprintf(b,"%-6s%s: %lx (error %lu)\n",ok?"ok":"WRONG",t,v,GetLastError());printf("%s",b);OutputDebugStringA(b);bad+=!ok;}
static DWORD prot(HANDLE p,void*a){MEMORY_BASIC_INFORMATION m;memset(&m,0,sizeof m);VirtualQueryEx(p,a,&m,sizeof m);return m.Protect;}
int main(int c,char**v){if(c>1){Sleep(10);return 7;}
 char s[MAX_PATH+9];GetModuleFileNameA(0,s+1,MAX_PATH);s[0]='"';strcat(s,"\" child");STARTUPINFOA i={sizeof i};PROCESS_INFORMATION p;
 const char*f[]={"NtCreateFile","NtOpenFile","NtSetInformationThread","NtOpenThreadToken","NtMapViewOfSection"};
 for(int round=0;round<3;round++){ck(CreateProcessA(0,s,0,0,0,CREATE_SUSPENDED,0,0,&i,&p),"child",round);
 for(int k=0;k<5;k++){char*a=(char*)GetProcAddress(GetModuleHandleA("ntdll"),f[k]);BYTE b[16];SIZE_T n;DWORD o=0,o2=0;
  if(!k)ck(prot(p.hProcess,a)==PAGE_EXECUTE_READ,"rights before",prot(p.hProcess,a));
  ck(ReadProcessMemory(p.hProcess,a,b,16,&n)&&!memcmp(a,b,16),f[k],*(DWORD*)b);
  if(round==2){ck(VirtualProtectEx(p.hProcess,a,16,PAGE_EXECUTE_READWRITE,&o)&&o==PAGE_EXECUTE_READ," make it writable with run",o);}
  else ck(VirtualProtectEx(p.hProcess,a,16,PAGE_WRITECOPY,&o)&&o==PAGE_EXECUTE_READ," make it write-copy, old rights",o);
  if(round)ck(WriteProcessMemory(p.hProcess,a,b,16,&n)," write",prot(p.hProcess,a));
  ck(VirtualProtectEx(p.hProcess,a,16,o,&o2)," old rights back, were",o2);ck(prot(p.hProcess,a)==PAGE_EXECUTE_READ," rights now",prot(p.hProcess,a));}
 ResumeThread(p.hThread);DWORD e=0;WaitForSingleObject(p.hProcess,8000);GetExitCodeProcess(p.hProcess,&e);ck(e==7,"child ended with",e);TerminateProcess(p.hProcess,1);}
 char t[40];sprintf(t,"patchchild: %d wrong\n",bad);printf("%s",t);OutputDebugStringA(t);return bad;}
