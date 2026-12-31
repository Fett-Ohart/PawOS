/* dllsearch.c : where does the system look for a library? GPL-2.0-or-later, Rune Paw.
   Needs next to it: dllapp.dll (stands alone) and the folder "side" with dllmain.dll, which imports dllhelp.dll from the same folder. */
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
static void say(const char *f, ...){char b[600];va_list a;va_start(a,f);vsnprintf(b,sizeof b-2,f,a);va_end(a);strcat(b,"\n");OutputDebugStringA(b);printf("%s",b);fflush(stdout);}
#define DEF 0x1000
#define SYS 0x800
#define USER 0x400
#define APP 0x200
#define OWN 0x100
static int wrong;
static void t(const char *what, HMODULE m, DWORD err, DWORD want){int ok=want?(!m&&err==want):m!=0;if(!ok)wrong++;
 say("%-5s %-62s %s %lu",ok?"ok":"WRONG",what,m?"loaded":"error",m?0:err);if(m)FreeLibrary(m);}
#define T(what,call,want) do{SetLastError(0);HMODULE m=call;t(what,m,GetLastError(),want);}while(0)
int main(void){char here[MAX_PATH],own[MAX_PATH],dir[MAX_PATH];WCHAR dirw[MAX_PATH];
 SetErrorMode(SEM_FAILCRITICALERRORS);GetModuleFileNameA(0,here,MAX_PATH);*strrchr(here,'\\')=0;
 sprintf(dir,"%s\\side",here);sprintf(own,"%s\\dllmain.dll",dir);MultiByteToWideChar(CP_ACP,0,dir,-1,dirw,MAX_PATH);
 HMODULE k=GetModuleHandleA("kernel32");
 PVOID(WINAPI*add)(PCWSTR)=(void*)GetProcAddress(k,"AddDllDirectory");BOOL(WINAPI*del)(PVOID)=(void*)GetProcAddress(k,"RemoveDllDirectory");
 BOOL(WINAPI*def)(DWORD)=(void*)GetProcAddress(k,"SetDefaultDllDirectories");if(!add||!del||!def){say("dllsearch: functions missing");return 1;}
 T("full path, helper beside it, no flags",LoadLibraryExA(own,0,0),126);
 T("the same with LOAD_WITH_ALTERED_SEARCH_PATH",LoadLibraryExA(own,0,8),0);
 T("the same with DLL_LOAD_DIR + DEFAULT_DIRS (Vulkan's loader)",LoadLibraryExA(own,0,OWN|DEF),0);
 T("the same with DEFAULT_DIRS only",LoadLibraryExA(own,0,DEF),126);
 T("name only with DLL_LOAD_DIR",LoadLibraryExA("dllmain.dll",0,OWN|DEF),87);
 T("both ways of asking at once",LoadLibraryExA(own,0,OWN|DEF|8),87);
 T("name only, folder not added",LoadLibraryExA("dllmain.dll",0,USER|SYS),126);
 PVOID c=add(dirw);if(!c){wrong++;say("WRONG AddDllDirectory: error %lu",GetLastError());}
 T("name only, folder added",LoadLibraryExA("dllmain.dll",0,USER|SYS),0);
 T("name only, folder added, DEFAULT_DIRS",LoadLibraryExA("dllmain.dll",0,DEF),0);
 T("name only, folder added, classic way",LoadLibraryA("dllmain.dll"),126);
 if(!del(c)){wrong++;say("WRONG RemoveDllDirectory");}
 T("name only, folder removed",LoadLibraryExA("dllmain.dll",0,USER|SYS),126);
 T("SetDllDirectory counts as an added folder",(SetDllDirectoryA(dir),LoadLibraryExA("dllmain.dll",0,USER|SYS)),0);SetDllDirectoryA(0);
 T("system library from SYSTEM32",LoadLibraryExA("version.dll",0,SYS),0);
 T("program's library from SYSTEM32",LoadLibraryExA("dllapp.dll",0,SYS),126);
 T("program's library from APPLICATION_DIR",LoadLibraryExA("dllapp.dll",0,APP|SYS),0);
 SetLastError(0);if(def(0)||GetLastError()!=87){wrong++;say("WRONG SetDefaultDllDirectories(0) says yes");}
 if(!def(SYS)){wrong++;say("WRONG SetDefaultDllDirectories(SYSTEM32)");}
 T("default SYSTEM32: program's library",LoadLibraryA("dllapp.dll"),126);
 T("default SYSTEM32: system library",LoadLibraryA("version.dll"),0);
 T("default SYSTEM32: altered path still works",LoadLibraryExA(own,0,8),0);
 def(DEF);T("default DEFAULT_DIRS: program's library",LoadLibraryA("dllapp.dll"),0);
 say("dllsearch: %d wrong",wrong);return wrong;}
