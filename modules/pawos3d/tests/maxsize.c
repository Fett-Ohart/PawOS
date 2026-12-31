/* maxsize.c : what does a program hear when its window is created and maximized? Compare PawOS with Wine or Windows.
   With SDL2.dll beside it, also what SDL makes of it. GPL-2.0-or-later, Rune Paw.
   Build: x86_64-w64-mingw32-gcc -O2 -s -static maxsize.c -o maxsize.exe */
#include <windows.h>
#include <stdio.h>
static void say(const char*f,...){char b[400];va_list a;va_start(a,f);vsnprintf(b,sizeof b,f,a);va_end(a);puts(b);fflush(stdout);OutputDebugStringA(b);OutputDebugStringA("\n");}
static LRESULT CALLBACK wp(HWND h,UINT m,WPARAM w,LPARAM l){RECT r;GetClientRect(h,&r);
 if(m==WM_WINDOWPOSCHANGING||m==WM_WINDOWPOSCHANGED){WINDOWPOS*p=(void*)l;say(" %s flags %04x size %dx%d client %ldx%ld zoomed %d",m==WM_WINDOWPOSCHANGED?"CHANGED ":"CHANGING",p->flags,p->cx,p->cy,r.right,r.bottom,IsZoomed(h));}
 if(m==WM_SIZE)say(" SIZE %d %dx%d client %ldx%ld",(int)w,LOWORD(l),HIWORD(l),r.right,r.bottom);
 return m==WM_WINDOWPOSCHANGED&&GetPropA(h,"eat")?0:DefWindowProcA(h,m,w,l);}
int main(int c,char**v){WNDCLASSA k={0};k.lpfnWndProc=wp;k.lpszClassName="maxsize";k.hInstance=GetModuleHandle(0);RegisterClassA(&k);
 for(int e=0;e<2;e++){say("window%s",e?" that answers CHANGED itself":"");HWND h=CreateWindowA("maxsize","t",WS_OVERLAPPEDWINDOW,50,50,1280,720,0,0,k.hInstance,0);if(e)SetPropA(h,"eat",(HANDLE)1);
  say("show");ShowWindow(h,SW_SHOW);say("maximize");ShowWindow(h,SW_MAXIMIZE);say("restore");ShowWindow(h,SW_RESTORE);say("destroy");DestroyWindow(h);}
 HMODULE s=LoadLibraryA("SDL2.dll");if(!s)return 0;
#define F(r,n,...) r(*n)(__VA_ARGS__)=(void*)GetProcAddress(s,#n)
 F(int,SDL_Init,unsigned);F(void*,SDL_CreateWindow,const char*,int,int,int,int,unsigned);F(int,SDL_PollEvent,void*);F(void,SDL_GetWindowSize,void*,int*,int*);F(void,SDL_GetWindowSizeInPixels,void*,int*,int*);F(unsigned,SDL_GetWindowFlags,void*);F(void,SDL_Delay,unsigned);
 F(void*,SDL_CreateRenderer,void*,int,unsigned);F(int,SDL_GetRendererOutputSize,void*,int*,int*);
 F(int,SDL_SetWindowFullscreen,void*,unsigned);F(int,SDL_RenderClear,void*);F(void,SDL_RenderPresent,void*);F(void,SDL_DestroyWindow,void*);
 SDL_Init(0x20);
 for(int t=0;t<3;t++){int x,y;unsigned ev[32];void*ren=0;static const char*n[]={"maximized","full screen from the start","full screen later"};say("SDL window, %s",n[t]);
  void*w=SDL_CreateWindow("t",0x2fff0000,0x2fff0000,1280,720,0x20|(t==0?0x80:t==1?0x1001:0));
#define LOOK SDL_GetWindowSize(w,&x,&y);say(" size %dx%d",x,y);SDL_GetWindowSizeInPixels(w,&x,&y);say(" pixels %dx%d flags %x",x,y,SDL_GetWindowFlags(w));if(ren){SDL_GetRendererOutputSize(ren,&x,&y);say(" renderer %dx%d",x,y);}
  LOOK if(c>1){ren=SDL_CreateRenderer(w,-1,0);say("renderer %s",ren?"made":"FAILED");}
  if(ren&&t==2)for(int i=0;i<3;i++){SDL_RenderClear(ren);SDL_RenderPresent(ren);}
  if(t==2){say("full screen");SDL_SetWindowFullscreen(w,0x1001);LOOK}
  for(int i=0;i<20;i++){while(SDL_PollEvent(ev))if(ev[0]==0x200)say(" event %u: %d %d",ev[3]&255,ev[4],ev[5]);if(ren&&i<3){SDL_RenderClear(ren);SDL_RenderPresent(ren);}SDL_Delay(50);}
  LOOK SDL_DestroyWindow(w);}
 return 0;}
