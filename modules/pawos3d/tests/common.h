/* Shared by the PawOS 3D test programs. GPL-2.0-or-later, Rune Paw. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <math.h>
/* Every line begins with the seconds since the program was started, loading its libraries included */
static double age(void){FILETIME a,b;SYSTEMTIME n;ULARGE_INTEGER x,y;GetProcessTimes(GetCurrentProcess(),&a,&b,&b,&b);GetSystemTime(&n);SystemTimeToFileTime(&n,&b);x.LowPart=a.dwLowDateTime;x.HighPart=a.dwHighDateTime;y.LowPart=b.dwLowDateTime;y.HighPart=b.dwHighDateTime;return (double)(LONGLONG)(y.QuadPart-x.QuadPart)/1e7;}
static char reason[600]; /* the last thing that went wrong */
static void say(const char *f, ...){char b[700];int n=sprintf(b,"%7.1f s  ",age());va_list a;va_start(a,f);vsnprintf(b+n,600,f,a);va_end(a);
 if(!strncmp(b+n,"FAILED",6)||!strncmp(b+n,"CRASH",5))strcpy(reason,b+n);strcat(b,"\n");OutputDebugStringA(b);printf("%s",b);fflush(stdout);}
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
static char doing[200]; /* what the empty window says until the first picture is there */
static LRESULT CALLBACK wp(HWND h,UINT m,WPARAM w,LPARAM l){if(m==WM_CLOSE||(m==WM_KEYDOWN&&w==VK_ESCAPE)){quit=1;return 0;}if(m==WM_ERASEBKGND)return 1;
 if(m==WM_PAINT&&*doing){PAINTSTRUCT p;RECT r;HDC d=BeginPaint(h,&p);GetClientRect(h,&r);FillRect(d,&r,GetStockObject(WHITE_BRUSH));InflateRect(&r,-20,-40);SetBkMode(d,TRANSPARENT);DrawTextA(d,doing,-1,&r,DT_CENTER|DT_WORDBREAK);EndPaint(h,&p);return 0;}
 return DefWindowProcA(h,m,w,l);}
static HWND main_window;
static HWND window(const char *t,int w,int h){WNDCLASSA c={0};c.lpfnWndProc=wp;c.hInstance=GetModuleHandleA(0);c.lpszClassName="paw3d";c.hCursor=LoadCursor(0,IDC_ARROW);RegisterClassA(&c);
 RECT r={0,0,w,h};DWORD y=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;AdjustWindowRect(&r,y,0);return main_window=CreateWindowA("paw3d",t,y|WS_VISIBLE,60,40,r.right-r.left,r.bottom-r.top,0,0,c.hInstance,0);}
static void pump(void){MSG m;while(PeekMessageA(&m,0,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageA(&m);}}
/* The next step: into the log and into the empty window */
static void step(const char*t){say("%s",t);snprintf(doing,sizeof doing,"%s\n\nThis can take some minutes from a slow stick. Please wait.",t);InvalidateRect(main_window,0,0);UpdateWindow(main_window);pump();}
/* pawcubes.exe waits for this */
static void first_picture(void){HANDLE e=OpenEventA(EVENT_MODIFY_STATE,0,"PawCubesFirstPicture");*doing=0;say("the first pictures are shown");if(e){SetEvent(e);CloseHandle(e);}}
/* It stops here. Started by pawcubes.exe, a box stays open and says why */
static int fail(void){const char*w="The driver turned something down.";char b[900];
 if(strstr(reason,"= -4")||strstr(reason,"887a0005")||strstr(reason,"887a0006")||strstr(reason,"887a0007")||strstr(reason,"887a0020")||strstr(reason,"88760868"))w="The graphics chip stopped answering, or its driver gave up.";
 else if(strstr(reason,"= -1 ")||strstr(reason,"= -2 ")||strstr(reason,"8007000e"))w="There wasn't enough memory.";
 else if(strstr(reason,"no device")||strstr(reason,"= -9 ")||strstr(reason,"= -3 "))w="No driver for this chip answered.";
 if(!GetEnvironmentVariableA("PAWCUBES",b,9))return 1;
 snprintf(b,sizeof b,"This cube stopped. %s\n\nIt's all in the log already, you only need to press OK.\n\nFor Claude: %s",w,reason);MessageBoxA(0,b,"The cube stopped",MB_ICONWARNING|MB_TOPMOST|MB_SETFOREGROUND);return 1;}
static int ended(const char*who,int frames){say("%s: %d frames, %s",who,frames,quit?"the window was closed by hand, bye":"the time was up, bye");return quit?2:0;}
/* The chip that is wanted, by a part of its name. DXVK reads the same variable */
static const char*wanted(void){static char b[80];return GetEnvironmentVariableA("DXVK_FILTER_DEVICE_NAME",b,sizeof b)?b:"";}
static double now(void){LARGE_INTEGER f,c;QueryPerformanceFrequency(&f);QueryPerformanceCounter(&c);return (double)c.QuadPart/f.QuadPart;}
/* Column-major, z 0..1, y up when flip=1, y down (Vulkan) when flip=-1. */
static void matrix(float *o,double t,float aspect,float flip){float a=t*.9f,b=.6f,ca=cosf(a),sa=sinf(a),cb=cosf(b),sb=sinf(b);
 float r[3][3]={{ca,0,sa},{sb*sa,cb,-sb*ca},{-cb*sa,sb,cb*ca}};float f=1.7f,n=.1f,z=50;int i;
 for(i=0;i<3;i++){o[i*4]=r[0][i]*f/aspect;o[i*4+1]=r[1][i]*f*flip;o[i*4+2]=r[2][i]*z/(z-n);o[i*4+3]=r[2][i];}
 o[12]=o[13]=0;o[14]=(5-n)*z/(z-n);o[15]=5;}
static void timing(HWND h,const char *who){static double last,sum,worst;static int n,first=1;double t=now(),d;char b[120];
 if(first){first=0;last=t;return;}d=(t-last)*1000;last=t;sum+=d;n++;if(d>worst)worst=d;
 if(sum>1000){sprintf(b,"%s: %.1f frames a second, %.2f ms a frame, slowest %.2f ms",who,n*1000/sum,sum/n,worst);SetWindowTextA(h,b);say("%s",b);sum=worst=0;n=0;}}
