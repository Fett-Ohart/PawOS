/* Shared by the PawOS 3D test programs. GPL-2.0-or-later, Rune Paw. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <math.h>
static void say(const char *f, ...){char b[600];va_list a;va_start(a,f);vsnprintf(b,sizeof b-2,f,a);va_end(a);strcat(b,"\n");
 OutputDebugStringA(b);printf("%s",b);fflush(stdout);}
static void where(void*a){HMODULE m=0;char n[MAX_PATH]="?";if(GetModuleHandleExA(6,(char*)a,&m)&&m)GetModuleFileNameA(m,n,sizeof n);say("   %s +%llx",strrchr(n,'\\')?strrchr(n,'\\')+1:n,(unsigned long long)((char*)a-(char*)m));}
static LONG CALLBACK crash(EXCEPTION_POINTERS*e){DWORD c=e->ExceptionRecord->ExceptionCode;CONTEXT x=*e->ContextRecord;int i;static LONG once;if((c>>28)!=0xC||c==0xC0000008||InterlockedIncrement(&once)>3)return EXCEPTION_CONTINUE_SEARCH;
 say("CRASH %08lx at %p, address %llx, thread %lu",c,e->ExceptionRecord->ExceptionAddress,(unsigned long long)e->ExceptionRecord->ExceptionInformation[1],GetCurrentThreadId());
#ifdef _WIN64
 if(!x.Rip){x.Rip=*(DWORD64*)x.Rsp;x.Rsp+=8;}for(i=0;i<14&&x.Rip;i++){DWORD64 b,f;void*h;where((void*)x.Rip);PRUNTIME_FUNCTION r=RtlLookupFunctionEntry(x.Rip,&b,0);if(r)RtlVirtualUnwind(0,b,x.Rip,r,&x,&h,&f,0);else{if(IsBadReadPtr((void*)x.Rsp,8))break;x.Rip=*(DWORD64*)x.Rsp;x.Rsp+=8;}}
#else /* no tables in 32-bit programs: follow the saved frame pointers, good enough as a hint */
 where((void*)x.Eip);for(i=0;i<14&&!IsBadReadPtr((void*)x.Ebp,8);i++){where(((void**)x.Ebp)[1]);x.Ebp=*(DWORD*)x.Ebp;}
#endif
 return EXCEPTION_CONTINUE_SEARCH;}
static void bye(void){say("exit() called");}
static int quit;
static LRESULT CALLBACK wp(HWND h,UINT m,WPARAM w,LPARAM l){if(m==WM_CLOSE||(m==WM_KEYDOWN&&w==VK_ESCAPE)){quit=1;return 0;}if(m==WM_ERASEBKGND)return 1;return DefWindowProcA(h,m,w,l);}
static HWND window(const char *t,int w,int h){WNDCLASSA c={0};c.lpfnWndProc=wp;c.hInstance=GetModuleHandleA(0);c.lpszClassName="paw3d";c.hCursor=LoadCursor(0,IDC_ARROW);RegisterClassA(&c);
 RECT r={0,0,w,h};AdjustWindowRect(&r,WS_OVERLAPPEDWINDOW,0);return CreateWindowA("paw3d",t,WS_OVERLAPPEDWINDOW|WS_VISIBLE,60,40,r.right-r.left,r.bottom-r.top,0,0,c.hInstance,0);}
static void pump(void){MSG m;while(PeekMessageA(&m,0,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageA(&m);}}
static double now(void){LARGE_INTEGER f,c;QueryPerformanceFrequency(&f);QueryPerformanceCounter(&c);return (double)c.QuadPart/f.QuadPart;}
/* Column-major, z 0..1, y up when flip=1, y down (Vulkan) when flip=-1. */
static void matrix(float *o,double t,float aspect,float flip){float a=t*.9f,b=.6f,ca=cosf(a),sa=sinf(a),cb=cosf(b),sb=sinf(b);
 float r[3][3]={{ca,0,sa},{sb*sa,cb,-sb*ca},{-cb*sa,sb,cb*ca}};float f=1.7f,n=.1f,z=50;int i;
 for(i=0;i<3;i++){o[i*4]=r[0][i]*f/aspect;o[i*4+1]=r[1][i]*f*flip;o[i*4+2]=r[2][i]*z/(z-n);o[i*4+3]=r[2][i];}
 o[12]=o[13]=0;o[14]=(5-n)*z/(z-n);o[15]=5;}
static void timing(HWND h,const char *who){static double last,sum,worst;static int n,first=1;double t=now(),d;char b[120];
 if(first){first=0;last=t;return;}d=(t-last)*1000;last=t;sum+=d;n++;if(d>worst)worst=d;
 if(sum>1000){sprintf(b,"%s: %.1f frames a second, %.2f ms a frame, slowest %.2f ms",who,n*1000/sum,sum/n,worst);SetWindowTextA(h,b);say("%s",b);sum=worst=0;n=0;}}
