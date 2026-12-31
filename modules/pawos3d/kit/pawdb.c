/* pawdb.c : lets Wine's Visual C++ runtimes (LGPL) run in PawOS: Wine's debug output does nothing here,
 * everything else goes on to ntdll. GPL-2.0-or-later, linking exception for these runtimes. */
#include <windows.h>
#include <string.h>
unsigned char __cdecl __wine_dbg_get_channel_flags(void*c){(void)c;return 0;}
int __cdecl __wine_dbg_header(int a,void*c,const char*f){(void)a;(void)c;(void)f;return -1;}
int __cdecl __wine_dbg_output(const char*s){(void)s;return 0;}
const char*__cdecl __wine_dbg_strdup(const char*s){static char b[16][512];static LONG n;char*r=b[InterlockedIncrement(&n)&15];strncpy(r,s,511);return r;}
BOOL WINAPI DllMain(HINSTANCE h,DWORD r,void*p){(void)h;(void)r;(void)p;return TRUE;}
