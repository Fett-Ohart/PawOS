/* fntable : growable tables of generated code, as V8 uses them. 64-bit only. GPL-2.0-or-later, Rune Paw */
#include <windows.h>
#include <stdio.h>
static int bad;static void ck(int ok,const char*t){char b[200];sprintf(b,"%-6s%s\n",ok?"ok":"WRONG",t);printf("%s",b);OutputDebugStringA(b);bad+=!ok;}
int main(){HMODULE n=GetModuleHandleA("ntdll");DWORD(NTAPI*add)(void**,RUNTIME_FUNCTION*,DWORD,DWORD,ULONG_PTR,ULONG_PTR)=(void*)GetProcAddress(n,"RtlAddGrowableFunctionTable");
 void(NTAPI*grow)(void*,DWORD)=(void*)GetProcAddress(n,"RtlGrowFunctionTable");void(NTAPI*del)(void*)=(void*)GetProcAddress(n,"RtlDeleteGrowableFunctionTable");
 ck(add&&grow&&del,"functions there");if(!add||!grow||!del)return 1;BYTE*c=VirtualAlloc(0,0x3000,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE);RUNTIME_FUNCTION*f=(void*)(c+0x2000);
 f[0].BeginAddress=0x100;f[0].EndAddress=0x200;f[0].UnwindData=0x2800;f[1].BeginAddress=0x200;f[1].EndAddress=0x400;f[1].UnwindData=0x2800;void*t=0;DWORD64 b=0;
 ck(!add(&t,f,1,2,(ULONG_PTR)c,(ULONG_PTR)c+0x1000)&&t,"add");ck(RtlLookupFunctionEntry((DWORD64)c+0x150,&b,0)==f&&b==(DWORD64)c,"first is found");
 ck(!RtlLookupFunctionEntry((DWORD64)c+0x250,&b,0),"second not yet");grow(t,2);ck(RtlLookupFunctionEntry((DWORD64)c+0x250,&b,0)==f+1,"second after growing");
 del(t);ck(!RtlLookupFunctionEntry((DWORD64)c+0x150,&b,0),"gone after deleting");char s[50];sprintf(s,"fntable: %d wrong\n",bad);printf("%s",s);OutputDebugStringA(s);return bad;}
