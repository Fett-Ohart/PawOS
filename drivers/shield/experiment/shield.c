/* PawOS Shield, experiment 1: puts the running PawOS inside an AMD-V guest, on every processor. */
#include "shield.h"
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long long u64;
typedef struct { u64 rcx,rdx,rbx,rbp,rsi,rdi,r8,r9,r10,r11,r12,r13,r14,r15; } REGS;
typedef struct { u8 *vmcb; u64 vmcb_pa; u8 *hsave; u8 *stack; u32 cpu; u64 exits; } VCPU;
#define C32(o) (*(volatile u32*)(v->vmcb+(o)))
#define C64(o) (*(volatile u64*)(v->vmcb+(o)))
#define C16(o) (*(volatile u16*)(v->vmcb+(o)))
#define C8(o)  (*(volatile u8*)(v->vmcb+(o)))
#define RIP 0x578
#define RAX 0x5F8
#define GIG512 512
void ShieldLaunch(void*, u64, void*, void*);
static u64 *Npt4,*Npt3,*Npt2,NptPa; static u8 *Msrpm; static u64 MsrpmPa,ZeroPa; static u8 *ZeroPage;
static u64 *Pool; static u32 PoolUsed; 
#define POOL 64
static VCPU Vcpu[64]; static volatile LONG Lock; static volatile u64 Stopped; static u32 HasNrip;

static inline u64 rdmsr(u32 m){u32 a,d;asm volatile("rdmsr":"=a"(a),"=d"(d):"c"(m));return a|((u64)d<<32);}
static inline void wrmsr(u32 m,u64 x){asm volatile("wrmsr"::"c"(m),"a"((u32)x),"d"((u32)(x>>32)));}
static inline void cpuid(u32 l,u32 s,u32*r){asm volatile("cpuid":"=a"(r[0]),"=b"(r[1]),"=c"(r[2]),"=d"(r[3]):"a"(l),"c"(s));}
static inline void outb(u16 p,u8 b){asm volatile("outb %0,%1"::"a"(b),"Nd"(p));}
static inline u8 inb(u16 p){u8 b;asm volatile("inb %1,%0":"=a"(b):"Nd"(p));return b;}
/* The shield's own voice: straight to the serial port, calls nothing in PawOS */
static void say(const char*s){for(;*s;s++){int n=100000;while(!(inb(0x3FD)&0x20)&&n--);outb(0x3F8,*s);}}
static void hex(u64 x){char b[17];int i;for(i=15;i>=0;i--,x>>=4)b[i]="0123456789abcdef"[x&15];b[16]=0;say(b);}
int _snprintf(char*,size_t,const char*,...);
#define LOG(...) do{char b_[160];_snprintf(b_,159,__VA_ARGS__);b_[159]=0;say(b_);}while(0)
static u64 pa(void*p){return MmGetPhysicalAddress(p).QuadPart;}
static void *grab(SIZE_T n){PHYSICAL_ADDRESS h;void*p;h.QuadPart=~0ULL>>12;p=MmAllocateContiguousMemory(n,h);if(p)RtlZeroMemory(p,n);return p;}

static u64 *leaf(u64 p)        /* the 4 KB entry for a physical page, splitting a 2 MB one if needed */
{
    u64 i=p>>21; u64 *t; u32 k;
    if(i>=GIG512*512ULL) return 0;
    if(Npt2[i]&0x80){
        if(PoolUsed>=POOL) return 0;
        t=Pool+512*PoolUsed++;
        for(k=0;k<512;k++) t[k]=(i<<21)|((u64)k<<12)|7;
        Npt2[i]=pa(t)|7;               /* pa() only reads page tables */
    }
    t=Pool+((Npt2[i]&~0xFFFULL)-pa(Pool))/8;
    return &t[(p>>12)&511];
}
static void inject(VCPU*v,u32 vec,u32 err){C64(0xA8)=vec|(3<<8)|(1<<11)|(1ULL<<31)|((u64)err<<32);}
static void next(VCPU*v,u32 len){C64(RIP)=(HasNrip&&C64(0xC8))?C64(0xC8):C64(RIP)+len;}
static void locked(int on){if(on){while(InterlockedExchange(&Lock,1))asm("pause");}else InterlockedExchange(&Lock,0);}

static void stop_write(VCPU*v,u64 p)
{
    u8*i=(u8*)C64(RIP);
    u64 n=InterlockedIncrement64((volatile LONG64*)&Stopped);
    if(n<=20){say("\r\n[SHIELD] stopped a write to sealed memory at ");hex(p);say(" from code at ");hex((u64)i);say("\r\n");}
    /* Experiment: a plain "mov %al,(%rcx)" is skipped, so the test program lives to tell. Anything else gets a fault. */
    if(i[0]==0x88&&i[1]==0x01) C64(RIP)+=2; else inject(v,13,0);
}
void ShieldExit(REGS*r,VCPU*v)
{
    u64 code=C64(0x70), ev=C64(0x88); u32 q[4];
    v->exits++;
    C32(0x5C)=0; C64(0xA8)=0;
    if(ev&(1ULL<<31)) C64(0xA8)=ev;    /* an interrupt was on its way in: deliver it again */
    switch(code){
    case 0x72:{                         /* CPUID */
        u32 l=(u32)C64(RAX); cpuid(l,(u32)r->rcx,q);
        if(l==1){q[2]|=1u<<31; q[2]=(q[2]&~(1u<<27))|((C64(0x548)>>18&1)<<27);}   /* honest: yes, something is underneath */
        if(l==0x80000001) q[2]&=~4u;    /* AMD-V is taken */
        if(l==0x40000000){q[0]=0x40000000;q[1]=0x4F776150;q[2]=0x69685320;q[3]=0x21646C65;} /* "PawO" " Shi" "eld!" */
        C64(RAX)=q[0];r->rbx=q[1];r->rcx=q[2];r->rdx=q[3]; next(v,2); break;}
    case 0x7C:{                         /* RDMSR / WRMSR */
        u32 m=(u32)r->rcx; u64 x;
        if(C64(0x78)&1){
            x=(u32)C64(RAX)|(r->rdx<<32);
            if(m==0xC0000080) C64(0x4D0)=x|0x1000;
            else {inject(v,13,0);break;}
        }else{
            if(m==0xC0000080) x=C64(0x4D0)&~0x1000ULL; else if(m==0xC0010114) x=0x10; else x=0;
            C64(RAX)=(u32)x; r->rdx=x>>32;
        }
        next(v,2); break;}
    case 0x81:{                         /* VMMCALL, from the kernel only */
        u64 a=r->rdx,n=r->r8,res=0; u64*e;
        if(C8(0x4CB)){inject(v,6,0);C64(0xA8)&=~(1ULL<<11);break;}
        switch(r->rcx){
        case CALL_HELLO: res=SHIELD_MAGIC; break;
        case CALL_COUNT: res=Stopped; break;
        case CALL_SEAL: locked(1); for(res=1;n--;a+=4096){e=leaf(a);if(e)*e&=~2ULL;else res=0;} locked(0); C32(0x5C)=1; break;
        case CALL_HIDE: locked(1); e=leaf(a); if(e){*e=ZeroPa|5;res=1;} locked(0); C32(0x5C)=1; break;
        case CALL_PEEK: res=*(u64*)((u8*)r->r8)^0x5A5A5A5A5A5A5A5AULL; break;
        }
        C64(RAX)=res; next(v,3); break;}
    case 0x400:{                        /* nested page fault */
        u64 p=C64(0x80);
        if((C64(0x78)&3)==3) stop_write(v,p);
        else {say("\r\n[SHIELD] odd page fault ");hex(p);say(" ");hex(C64(0x78));say("\r\n");inject(v,13,0);}
        break;}
    case 0x80: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: inject(v,6,0); C64(0xA8)&=~(1ULL<<11); break;
    default:
        say("\r\n[SHIELD] can't go on, exit ");hex(code);say(" rip ");hex(C64(RIP));say("\r\n");
        for(;;) asm("hlt");
    }
}
static void seg(VCPU*v,u32 off,u16 sel,u64 gdt)
{
    u8*d=(u8*)(gdt+(sel&~7)); u32 lim; 
    asm volatile("lsl %1,%0":"=r"(lim):"r"((u32)sel):"cc");
    C16(off)=sel;
    if(!(sel&~3)){C16(off+2)=0;C32(off+4)=0;C64(off+8)=0;return;}
    C16(off+2)=d[5]|((d[6]&0xF0)<<4); C32(off+4)=lim;
    C64(off+8)=d[2]|(d[3]<<8)|((u64)d[4]<<16)|((u64)d[7]<<24);
}
static void raise(VCPU*v)
{
    struct{u16 l;u64 b;}__attribute__((packed)) g,i; u16 s; u64 x; KIRQL q;
    KeRaiseIrql(DISPATCH_LEVEL,&q);
    asm volatile("sgdt %0":"=m"(g)); asm volatile("sidt %0":"=m"(i));
    asm volatile("mov %%es,%0":"=r"(s)); seg(v,0x400,s,g.b);
    asm volatile("mov %%cs,%0":"=r"(s)); seg(v,0x410,s,g.b);
    asm volatile("mov %%ss,%0":"=r"(s)); seg(v,0x420,s,g.b);
    asm volatile("mov %%ds,%0":"=r"(s)); seg(v,0x430,s,g.b);
    C32(0x464)=g.l;C64(0x468)=g.b;C32(0x484)=i.l;C64(0x488)=i.b;
    wrmsr(0xC0000080,rdmsr(0xC0000080)|0x1000);
    wrmsr(0xC0010117,pa(v->hsave));
    C32(0x0C)=(1u<<18)|(1u<<28)|(1u<<31); C32(0x10)=0x7F;
    C64(0x48)=MsrpmPa; C32(0x58)=1; C32(0x5C)=1; C64(0x90)=1; C64(0xB0)=NptPa;
    C64(0x4D0)=rdmsr(0xC0000080);
    asm volatile("mov %%cr4,%0":"=r"(x));C64(0x548)=x; asm volatile("mov %%cr3,%0":"=r"(x));C64(0x550)=x;
    asm volatile("mov %%cr0,%0":"=r"(x));C64(0x558)=x; asm volatile("mov %%dr7,%0":"=r"(x));C64(0x560)=x;
    asm volatile("mov %%dr6,%0":"=r"(x));C64(0x568)=x; asm volatile("mov %%cr2,%0":"=r"(x));C64(0x640)=x;
    C64(0x668)=rdmsr(0x277);
    ShieldLaunch(v->vmcb,v->vmcb_pa,v->stack+16384,v);   /* returns INSIDE */
    KeLowerIrql(q);
}
static void kernel_text(u64*start,u64*len)
{
    UNICODE_STRING n; u8*b; u32 pe,k; u16 cnt; u8*s;
    RtlInitUnicodeString(&n,L"KeBugCheckEx"); b=(u8*)((u64)MmGetSystemRoutineAddress(&n)&~0xFFFULL);
    while(*(u16*)b!=0x5A4D||*(u32*)(b+0x3C)>0x1000||*(u32*)(b+*(u32*)(b+0x3C))!=0x4550) b-=4096;
    pe=*(u32*)(b+0x3C); cnt=*(u16*)(b+pe+6); s=b+pe+24+*(u16*)(b+pe+20); *start=*len=0;
    for(k=0;k<cnt;k++,s+=40) if(!__builtin_memcmp(s,".text\0",6)){*start=(u64)b+*(u32*)(s+12);*len=*(u32*)(s+8);}
}
static KEVENT Done; static NTSTATUS Result;
static void NTAPI work(void*x)
{
    u32 q[4],c,n=0,k; KAFFINITY act=KeQueryActiveProcessors(); u64 s,l,p,ok=1; u64*secret; static VCPU*v;
    for(;act;act&=act-1)n++;
    Result=STATUS_NOT_SUPPORTED;
    cpuid(0x80000000,0,q); if(q[0]<0x8000000A) goto out;
    cpuid(0x80000001,0,q); if(!(q[2]&4)){LOG("[SHIELD] no AMD-V here, PawOS goes on without\r\n");goto out;}
    if(rdmsr(0xC0010114)&0x10){LOG("[SHIELD] AMD-V is switched off in the BIOS\r\n");goto out;}
    cpuid(0x8000000A,0,q); if(!(q[3]&1)){LOG("[SHIELD] no nested paging\r\n");goto out;} HasNrip=q[3]&8;
    Result=STATUS_INSUFFICIENT_RESOURCES;
    Npt4=grab(4096);Npt3=grab(4096);Npt2=grab(GIG512*4096);Pool=grab(POOL*4096);Msrpm=grab(8192);ZeroPage=grab(4096);secret=grab(4096);
    if(!Npt4||!Npt3||!Npt2||!Pool||!Msrpm||!ZeroPage||!secret) goto out;
    Npt4[0]=pa(Npt3)|7; for(k=0;k<GIG512;k++)Npt3[k]=pa(Npt2+512*k)|7;
    for(k=0;k<GIG512*512;k++)Npt2[k]=((u64)k<<21)|0x87;
    NptPa=pa(Npt4);MsrpmPa=pa(Msrpm);ZeroPa=pa(ZeroPage);
    Msrpm[0x800+0x80/4]|=3;                                   /* EFER */
    Msrpm[0x1000+0x114/4]|=3; Msrpm[0x1000+0x117/4]|=3<<6;    /* VM_CR, VM_HSAVE_PA */
    for(c=0;c<n;c++){ v=&Vcpu[c]; v->cpu=c; v->vmcb=grab(4096);v->hsave=grab(4096);v->stack=grab(16384);
        if(!v->vmcb||!v->hsave||!v->stack) goto out; v->vmcb_pa=pa(v->vmcb); }
    for(c=0;c<n;c++){ KeSetSystemAffinityThread((KAFFINITY)1<<c); raise(&Vcpu[c]);
        LOG("[SHIELD] processor %u is inside: %s\r\n",c,ShieldCall(CALL_HELLO,0,0)==SHIELD_MAGIC?"yes":"NO"); }
    KeRevertToUserAffinityThread();
    kernel_text(&s,&l); LOG("[SHIELD] kernel code %p, %u KB\r\n",(void*)s,(u32)(l>>10));
    for(p=s;p<s+l;p+=4096) ok&=ShieldCall(CALL_SEAL,pa((void*)p)&~0xFFFULL,1);
    LOG("[SHIELD] kernel sealed: %s\r\n",ok?"yes":"NO");
    secret[0]=0x1122334455667788ULL;
    LOG("[SHIELD] secret before hiding, seen from PawOS: %I64x\r\n",secret[0]);
    ShieldCall(CALL_HIDE,pa(secret),0); LOG("[SHIELD] secret after hiding, seen from PawOS: %I64x\r\n",*(volatile u64*)secret);
    LOG("[SHIELD] the shield itself still has it: %s\r\n",(ShieldCall(CALL_PEEK,0,(u64)secret)^0x5A5A5A5A5A5A5A5AULL)==0x1122334455667788ULL?"yes":"NO");
    Result=STATUS_SUCCESS;
out: KeSetEvent(&Done,0,FALSE); PsTerminateSystemThread(0);
}
NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT d,PUNICODE_STRING r)
{
    HANDLE h; NTSTATUS st; (void)d;(void)r;
    KeInitializeEvent(&Done,NotificationEvent,FALSE);
    st=PsCreateSystemThread(&h,THREAD_ALL_ACCESS,0,0,0,(void*)work,0); if(!NT_SUCCESS(st))return st; ZwClose(h);
    KeWaitForSingleObject(&Done,Executive,KernelMode,FALSE,0);
    return Result;   /* no unload routine: a shield that can be unloaded isn't one */
}
