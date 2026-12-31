/* rtcheck.c : can the runtime libraries games bring along be loaded and used? 0 wrong is good. GPL-2.0-or-later */
#include <windows.h>
#include <stdio.h>
static int wrong;
static HMODULE L(const char*d){SetLastError(0);HMODULE h=LoadLibraryA(d);char p[MAX_PATH]="";if(h)GetModuleFileNameA(h,p,sizeof p);printf("%-20s %s\n",d,h?p:"NOT LOADED");if(!h){printf("   error %lu\n",GetLastError());wrong++;}return h;}
int main(void){setvbuf(stdout,0,_IONBF,0);
 const char*r[]={"msvcr100","msvcr110","msvcr120","ucrtbase"};
 for(int i=0;i<4;i++){char n[32];sprintf(n,"%s.dll",r[i]);HMODULE h=L(n);if(!h)continue;
  void*(*m)(size_t)=(void*)GetProcAddress(h,"malloc");void(*f)(void*)=(void*)GetProcAddress(h,"free");double(*s)(double)=(void*)GetProcAddress(h,"sin");double(*at)(const char*)=(void*)GetProcAddress(h,"atof");void*(*fo)(const char*,const char*)=(void*)GetProcAddress(h,"fopen");int(*fc)(void*)=(void*)GetProcAddress(h,"fclose");
  if(!m||!f||!s||!at||!fo||!fc){printf("   functions missing\n");wrong++;continue;}
  char*p=m(100000);if(!p){wrong++;continue;}memset(p,1,100000);f(p);if(s(0)!=0||at("2.5")!=2.5){printf("   wrong sums\n");wrong++;}
  void*q=fo("rtcheck.tmp","w");if(!q){printf("   fopen failed\n");wrong++;}else fc(q);DeleteFileA("rtcheck.tmp");}
 const char*o[]={"msvcp100","msvcp110","msvcp120","msvcp140","msvcp140_1","msvcp140_2","vcruntime140","vcruntime140_1","concrt140","vcomp110","vcomp120","vcomp140","xinput1_3","xinput1_4","xinput9_1_0","x3daudio1_7","xapofx1_5","xaudio2_7","xaudio2_8","xaudio2_9","d3dcompiler_43","d3dcompiler_47","d3dx11_43","d3dx9_43","dinput8","dsound","winmm","wininet","winhttp","bcrypt","dbghelp","opengl32","hid","setupapi","iphlpapi","psapi","version","avrt"};
 for(unsigned i=0;i<sizeof o/sizeof*o;i++){char n[32];sprintf(n,"%s.dll",o[i]);L(n);}
 printf("rtcheck: %d wrong\n",wrong);return wrong!=0;}
