/* PawOS check: a DLL with thread local variables. GPL-2.0-or-later, Rune Paw. */
#include <windows.h>
extern ULONG _tls_index;extern char _tls_start[];
/* mingw's own __thread doesn't use the system's TLS, so put it there by hand */
__attribute__((section(".tls$BBB"),used,aligned(16))) static LONG first=1234;
__attribute__((section(".tls$CCC"),used)) static LONG second=5678;
#define MINE(v) (LONG*)(((char**)__readgsqword(0x58))[_tls_index]+((char*)&(v)-_tls_start))
static LONG atts=-1;
__declspec(dllexport) LONG* a(void){return MINE(first);}
__declspec(dllexport) LONG* b(void){return MINE(second);}
__declspec(dllexport) LONG seen(void){return atts;}
BOOL WINAPI DllMain(HINSTANCE h,DWORD r,void*p){if(r==DLL_PROCESS_ATTACH)atts=*MINE(first);return TRUE;}
