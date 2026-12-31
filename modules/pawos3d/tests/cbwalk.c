/* Looks at a thread's registers and back through its stack, as debuggers, crash reporters and
 * Chromium's profiler do: from inside a window callback, and from another thread that pauses it.
 * 64-bit only. Prints one line per check and "cbwalk: N wrong". */
#include <windows.h>
#include <stdio.h>
#include <string.h>
static int bad,seen;
static void say(int ok,const char*w,ULONG64 v){char b[160];if(!ok)bad++;sprintf(b,"%s %s (%llx)\n",ok?"ok   ":"WRONG",w,v);fputs(b,stdout);if(!ok)OutputDebugStringA(b);}
void with_regs(void*f,void*a,void*b,void*c);
extern char with_regs_ret[];
asm(".text\n.globl with_regs\n.seh_proc with_regs\nwith_regs:\n"
"push %rbp\n.seh_pushreg %rbp\npush %rbx\n.seh_pushreg %rbx\npush %rsi\n.seh_pushreg %rsi\npush %rdi\n.seh_pushreg %rdi\n"
"push %r12\n.seh_pushreg %r12\npush %r13\n.seh_pushreg %r13\npush %r14\n.seh_pushreg %r14\npush %r15\n.seh_pushreg %r15\n"
"sub $40,%rsp\n.seh_stackalloc 40\n.seh_endprologue\n"
"mov $0x1111,%rbp\nmov $0x2222,%rbx\nmov $0x3333,%rsi\nmov $0x4444,%rdi\nmov $0x5555,%r12\nmov $0x6666,%r13\nmov $0x7777,%r14\nmov $0x8888,%r15\n"
"mov %rcx,%rax\nmov %rdx,%rcx\nmov %r8,%rdx\nmov %r9,%r8\n"
"call *%rax\n.globl with_regs_ret\nwith_regs_ret:\nnop\nadd $40,%rsp\npop %r15\npop %r14\npop %r13\npop %r12\npop %rdi\npop %rsi\npop %rbx\npop %rbp\nret\n.seh_endproc\n");
static int blank;static char callback[]="KiUserCallbackDispatcher";
static void regs(const char*n,CONTEXT*c){static const char*N[]={"rbp","rbx","rsi","rdi","r12","r13","r14","r15"};ULONG64 v[]={c->Rbp,c->Rbx,c->Rsi,c->Rdi,c->R12,c->R13,c->R14,c->R15};char b[99];for(int i=0;i<8;i++){sprintf(b,"%s: %s",n,N[i]);say(v[i]==0x1111u*(i+1),b,v[i]);}}
static int walk(CONTEXT*c){int n=0;static ULONG64 cb,ce;if(!cb){ULONG64 base;cb=(ULONG64)GetProcAddress(GetModuleHandleA("ntdll"),callback);RUNTIME_FUNCTION*f=RtlLookupFunctionEntry(cb,&base,0);ce=f?base+f->EndAddress:cb+1;}
 while(c->Rip&&n<100&&c->Rip!=(ULONG64)with_regs_ret){ULONG64 base,ef;void*h;MEMORY_BASIC_INFORMATION i;if(!VirtualQuery((void*)c->Rsp,&i,sizeof i)||i.State!=MEM_COMMIT)break;int k=c->Rip>=cb&&c->Rip<ce;
  RUNTIME_FUNCTION*f=RtlLookupFunctionEntry(c->Rip,&base,0);if(f)RtlVirtualUnwind(0,base,c->Rip,f,c,&h,&ef,0);else{c->Rip=*(ULONG64*)c->Rsp;c->Rsp+=8;}
  if(k)blank=!(c->Rbp|c->Rbx|c->Rsi|c->Rdi|c->R12|c->R13|c->R14|c->R15);n++;}
 return c->Rip==(ULONG64)with_regs_ret;}
static HANDLE in,out;static volatile int go;
/* wait until the thread has our values in its registers: on a busy PC it may take a while to start */
static void settle(HANDLE t){for(int i=0;i<50;i++){CONTEXT*c=_aligned_malloc(sizeof*c,16);memset(c,0,sizeof*c);c->ContextFlags=CONTEXT_FULL;Sleep(20);SuspendThread(t);GetThreadContext(t,c);ResumeThread(t);int ok=c->R15==0x8888||c->Rbp==0x1111;_aligned_free(c);if(ok)break;}}
static LRESULT CALLBACK wp(HWND w,UINT m,WPARAM a,LPARAM b){
 if(m==WM_CREATE){CONTEXT c;RtlCaptureContext(&c);seen=1;blank=0;say(walk(&c),"callback: the walk gets back to the maker",c.Rip);say(!blank,"callback: registers aren't blank at the kernel's door",blank);regs("callback",&c);
  if(in){SetEvent(in);WaitForSingleObject(out,5000);}}
 return DefWindowProcA(w,m,a,b);}
static void make(void){HWND w=CreateWindowA("cbwalk","x",WS_POPUP,0,0,9,9,0,0,0,0);if(w)DestroyWindow(w);}
static void turn(volatile int*p){while(!*p);}
static DWORD WINAPI waiter(void*x){with_regs((void*)GetProcAddress(GetModuleHandleA("ntdll"),"NtWaitForSingleObject"),x,0,0);return 0;}
static DWORD WINAPI sleeper(void*x){LARGE_INTEGER t;t.QuadPart=-10000000;with_regs((void*)GetProcAddress(GetModuleHandleA("ntdll"),"NtDelayExecution"),0,&t,0);return 0;}
static DWORD WINAPI spinner(void*x){with_regs((void*)turn,(void*)&go,0,0);return 0;}
static DWORD WINAPI windower(void*x){with_regs((void*)make,0,0,0);return 0;}
static void look(const char*n,HANDLE t,int direct){CONTEXT*c=_aligned_malloc(sizeof*c,16);char b[99];memset(c,0,sizeof*c);SuspendThread(t);c->ContextFlags=CONTEXT_FULL;say(GetThreadContext(t,c),n,GetLastError());if(direct){sprintf(b,"%s, as it stands",n);regs(b,c);}blank=0;int g=walk(c);ResumeThread(t);sprintf(b,"%s, the walk gets back",n);say(g,b,c->Rip);sprintf(b,"%s, no blank registers",n);say(!blank,b,blank);sprintf(b,"%s, walked",n);regs(b,c);}
int main(void){WNDCLASSA c={0};c.lpfnWndProc=wp;c.lpszClassName="cbwalk";RegisterClassA(&c);with_regs((void*)make,0,0,0);say(seen,"WM_CREATE came",0);
 HANDLE e=CreateEvent(0,1,0,0),t=CreateThread(0,0,waiter,e,0,0);settle(t);look("paused while waiting",t,1);SetEvent(e);WaitForSingleObject(t,2000);
 t=CreateThread(0,0,sleeper,0,0,0);settle(t);look("paused while sleeping",t,1);WaitForSingleObject(t,2000);
 t=CreateThread(0,0,spinner,0,0,0);settle(t);look("paused while busy",t,1);go=1;WaitForSingleObject(t,2000);
 in=CreateEvent(0,0,0,0);out=CreateEvent(0,0,0,0);t=CreateThread(0,0,windower,0,0,0);WaitForSingleObject(in,5000);Sleep(100);look("paused in a callback",t,0);SetEvent(out);WaitForSingleObject(t,2000);
 char b[60];sprintf(b,"cbwalk: %d wrong\n",bad);fputs(b,stdout);OutputDebugStringA(b);fflush(stdout);return bad;}
