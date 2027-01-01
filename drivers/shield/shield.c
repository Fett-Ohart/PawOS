/*
 * PROJECT:     PawOS Shield
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A small layer underneath PawOS that even the kernel can't get past
 * COPYRIGHT:   Copyright 2027 Rune Paw
 *
 * Written from the public manuals: AMD64 Architecture Programmer's Manual, volume 2, chapter 15,
 * and Intel 64 and IA-32 Architectures Software Developer's Manual, volume 3C.
 *
 * One file on purpose (svm.c and vmx.c are included below): the Shield runs from a hidden copy of this
 * driver's image, so its code must never use an address that the loader filled in. In practice: code marked
 * INSIDE calls nothing of PawOS, and uses only static things.
 */
#include <ntddk.h>
#include "shield.h"
#include <drivers/pawguard/pawseal.h>
PVOID NTAPI RtlPcToFileHeader(PVOID,PVOID*);

typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long long u64;
#define INSIDE static
#define GIGS 512                 /* physical memory the tables cover */
#define POOL 160                 /* spare 4 KB tables, each splits 2 MB */
#define BIG  0x80                /* this entry is a 2 MB page */
#define MAXCPU 64

typedef struct { u64 rcx,rdx,rbx,rbp,rsi,rdi,r8,r9,r10,r11,r12,r13,r14,r15,rax; } REGS;
typedef struct {
    u64 cr3; u8 gdtr[16]; u8 idtr[16]; u64 back; u8 oldg[16]; u8 oldi[16];   /* asm.S knows these places */
    u8 *ctl, *host, *stack; u64 ctl_pa, host_pa; u32 cpu,in;
} VCPU;

extern ULONG NTSYSAPI InitSafeBootMode;
NTSTATUS NTAPI ZwFlushBuffersFile(HANDLE,PIO_STATUS_BLOCK);
NTSTATUS NTAPI ZwFsControlFile(HANDLE,HANDLE,PIO_APC_ROUTINE,PVOID,PIO_STATUS_BLOCK,ULONG,PVOID,ULONG,PVOID,ULONG);
#define FSCTL_BTRFS_GET_DEFAULT_SUBVOL CTL_CODE(FILE_DEVICE_UNKNOWN,0x84c,METHOD_BUFFERED,FILE_ANY_ACCESS)
#define FSCTL_BTRFS_SET_SHIELD CTL_CODE(FILE_DEVICE_UNKNOWN,0x8a8,METHOD_BUFFERED,FILE_ANY_ACCESS)  /* drivers/filesystems/btrfs/btrfsioctl.h */
int __cdecl _snprintf(char*,size_t,const char*,...);
u64 AskAmd(u64,u64,u64); u64 AskIntel(u64,u64,u64);
void ShieldInside(void); void ShieldTrouble(void); void ShieldNmi(void);
int SvmLaunch(void*,u64,void*,void*); int VmxLaunch(void); void VmxDoor(void); void VmxBackOut(void*);

static u64 *Map4,*Map3,*Map2,Map4Pa,Map2Pa,*Pool,PoolPa; static u32 PoolUsed;
static u8 *Bits; static u64 BitsPa,ZeroPa,Wb;
static VCPU Vcpu[MAXCPU]; static volatile LONG Lock; static volatile LONG64 Stopped; volatile LONG NmiSeen;
static u8 *Arena,*Image,*Start; static u64 ArenaPa,ArenaSize,ArenaUsed,HostCr3,Gdt,Idt; static u32 ImageSize;
static BOOLEAN Amd; static u32 HasNrip,Width;
#define FRAME 0x000FFFFFFFFFF000ULL      /* the address bits of a page table entry */

static inline u64 rdmsr(u32 m){u32 a,d;asm volatile("rdmsr":"=a"(a),"=d"(d):"c"(m));return a|((u64)d<<32);}
static inline void wrmsr(u32 m,u64 x){asm volatile("wrmsr"::"c"(m),"a"((u32)x),"d"((u32)(x>>32)));}
static inline void cpuid(u32 l,u32 s,u32*r){asm volatile("cpuid":"=a"(r[0]),"=b"(r[1]),"=c"(r[2]),"=d"(r[3]):"a"(l),"c"(s));}
static inline void outb(u16 p,u8 b){asm volatile("outb %0,%1"::"a"(b),"Nd"(p));}
static inline u8 inb(u16 p){u8 b;asm volatile("inb %1,%0":"=a"(b):"Nd"(p));return b;}

/* ---- The Shield's voice: the first serial port, for tests ---- */
#ifdef SHIELD_TEST
INSIDE void say(const char*s){for(;*s;s++){int n=100000;while(!(inb(0x3FD)&0x20)&&n--);outb(0x3F8,*s);}}
#else
INSIDE void say(const char*s){(void)s;}
#endif
INSIDE void hex(u64 x){char b[17];int i;for(i=15;i>=0;i--,x>>=4)b[i]="0123456789abcdef"[x&15];b[16]=0;say(b);}

/* ---- Inside: used by both makers ---- */
INSIDE void locked(int on){if(on){while(__sync_lock_test_and_set(&Lock,1))asm volatile("pause");}else __sync_lock_release(&Lock);}

/* The PC can't go on: start it again rather than stand still. The marker file makes the next start leave the Shield out. */
INSIDE void restart(const char*why,u64 a,u64 b)
{
    int i; say("\r\n[SHIELD] ");say(why);say(" ");hex(a);say(" ");hex(b);say("\r\n");
    outb(0xCF9,2); for(i=0;i<100000;i++) asm volatile("pause");
    outb(0xCF9,6);
    for(i=0;i<1000000;i++) asm volatile("pause");
    outb(0x64,0xFE);
    for(;;) asm volatile("hlt");
}
void ShieldBroken(u64*sp){u64 x;asm volatile("mov %%cr2,%0":"=r"(x));restart("fault inside the Shield",sp[0]>>16?sp[0]:sp[1],x);}

/* Inside the Shield, physical memory lies at its own address. This finds the 4 KB entry of a page, splitting 2 MB if needed */
INSIDE u64 *leaf(u64 p)
{
    u64 i=p>>21,e,*m=(u64*)Map2Pa,*t; u32 k;
    if(i>=GIGS*512ULL||!(m[i]&7)) return 0;
    e=m[i];
    if(e&BIG){
        if(PoolUsed>=POOL) return 0;
        t=(u64*)PoolPa+512*PoolUsed++;
        for(k=0;k<512;k++) t[k]=(i<<21)|((u64)k<<12)|(e&0x3F);
        m[i]=(u64)t|7;
    }
    return (u64*)(m[i]&0x000FFFFFFFFFF000ULL)+((p>>12)&511);
}
INSIDE u32 kind(u64 p);            /* what the memory type bits of a table entry have to say there */
/* Above the first 512 GB the tables start out empty: some firmware puts devices (graphics cards, NVMe drives) up there.
   1 GB is added when PawOS first touches it. */
INSIDE int grow(u64 p)
{
    u64*t=(u64*)Map4Pa,*m; u32 k; int ok=0;
    if(p<(u64)GIGS<<30||p>>Width||p>>48) return 0;
    locked(1);
    if(!t[p>>39]&&PoolUsed<POOL) t[p>>39]=(PoolPa+4096ULL*PoolUsed++)|7;
    if(t[p>>39]){
        t=(u64*)(t[p>>39]&FRAME); k=(p>>30)&511;
        if(!t[k]&&PoolUsed<POOL){
            m=(u64*)PoolPa+512*PoolUsed++; p&=~0x3FFFFFFFULL;
            for(ok=0;ok<512;ok++) m[ok]=(p+((u64)ok<<21))|BIG|kind(p+((u64)ok<<21))|7;
            __sync_synchronize(); t[k]=(u64)m|7;
        }
        ok=t[k]!=0;
    }
    locked(0); return ok;
}
INSIDE u64 ask(REGS*r)
{
    u64 a=r->rdx,n=r->r8,res=0,*e;
    switch(r->rcx){
    case CALL_HELLO: return SHIELD_MAGIC;
    case CALL_COUNT: return Stopped;
    case CALL_FLUSH: return 1;                 /* asking is enough, see the callers */
    case CALL_SEAL: locked(1); for(res=1;n&&n<=0x100000;n--,a+=4096){e=leaf(a);if(e)*e&=~2ULL;else{res=0;break;}} locked(0); return res;
    case CALL_LOCK: locked(1); for(res=1,a=ArenaPa;a<ArenaPa+ArenaSize;a+=4096){e=leaf(a);if(e)*e=ZeroPa|Wb|5;else res=0;} locked(0); return res;
#ifdef SHIELD_TEST
    case CALL_WHERE: return ArenaPa;
#endif
    }
    return 0;
}
INSIDE void who(REGS*r,u64 cr4)                /* CPUID */
{
    u32 q[4],l=(u32)r->rax,s=(u32)r->rcx;
    cpuid(l,s,q);
    if(l==1){
        q[2]|=1u<<31;                          /* honest: yes, something is underneath */
        if(!Amd) q[2]&=~(1u<<5);               /* VT-x is taken */
        q[2]=(q[2]&~(1u<<27))|(u32)((cr4>>18&1)<<27);
    }
    if(l==7&&!s) q[2]=(q[2]&~(1u<<4))|(u32)((cr4>>22&1)<<4);
    if(l==0x80000001&&Amd) q[2]&=~4u;          /* AMD-V is taken */
    if((l>>8)==0x400000) q[0]=q[1]=q[2]=q[3]=0;
    if(l==0x40000000){q[0]=l;q[1]=SHIELD_NAME_B;q[2]=SHIELD_NAME_C;q[3]=SHIELD_NAME_D;}
    r->rax=q[0];r->rbx=q[1];r->rcx=q[2];r->rdx=q[3];
}
INSIDE int fine_xcr0(u64 x)
{
    u32 q[4]; cpuid(13,0,q);
    if(!(x&1)||(x&~(q[0]|((u64)q[3]<<32)))) return 0;
    if((x&4)&&!(x&2)) return 0;
    if(((x>>3)&3)==1||((x>>3)&3)==2) return 0;
    if((x&0xE0)&&((x&0xE0)!=0xE0||(x&6)!=6)) return 0;
    if(((x>>17)&3)==1||((x>>17)&3)==2) return 0;
    return 1;
}
INSIDE void stopped(u64 p,u64 rip)
{
    if(__sync_add_and_fetch(&Stopped,1)<=20){say("\r\n[SHIELD] stopped a write to sealed memory at ");hex(p);say(" from code at ");hex(rip);say("\r\n");}
}
#ifdef SHIELD_TEST
/* Only for test/nasty.c: its plain "mov %al,(%rcx)" is skipped, so that it lives to tell. Everything else gets a fault. */
INSIDE int test_skip(u64 cr3,u64 va)
{
    int s; u64 e=cr3&FRAME;
    for(s=39;s>=12;s-=9){
        if(e>>39) return 0;
        e=((u64*)e)[(va>>s)&511]; if(!(e&1)) return 0;
        if(s==12||(s<39&&(e&0x80))){e=(e&FRAME&~((1ULL<<s)-1))|(va&((1ULL<<s)-1));return !(e>>39)&&(e&4095)<4095&&((u8*)e)[0]==0x88&&((u8*)e)[1]==1;}
        e&=FRAME;
    }
    return 0;
}
#else
INSIDE int test_skip(u64 cr3,u64 va){(void)cr3;(void)va;return 0;}
#endif

/* ---- Outside: getting ready ---- */
static u64 pa(void*p){return MmGetPhysicalAddress(p).QuadPart;}
static void *grab(SIZE_T n){PHYSICAL_ADDRESS h;void*p;h.QuadPart=((u64)GIGS<<30)-1;p=MmAllocateContiguousMemory(n,h);if(p)RtlZeroMemory(p,n);return p;}
/* Everything the Shield owns lies in one piece of memory, so that it can be hidden in one go */
static void *take(u64 n){u8*p=Arena+ArenaUsed;n=(n+4095)&~4095ULL;if(ArenaUsed+n>ArenaSize)return 0;ArenaUsed+=n;return p;}
static u64 apa(void*p){return ArenaPa+((u8*)p-Arena);}
static void *in_copy(void*p){return Image+((u8*)p-Start);}
static u64 *step(u64*t,u32 i){if(!(t[i]&1)){u64*n=take(4096);if(!n)return 0;t[i]=apa(n)|3;return n;}return (u64*)(Arena+((t[i]&~0xFFFULL)-ArenaPa));}
/* The address of a function in asm.S, without asking the loader */
#define ADDR(f) ({void*p_;asm("lea " #f "(%%rip),%0":"=r"(p_));p_;})
static u32 Why;

#include "svm.c"
#include "vmx.c"
INSIDE u32 kind(u64 p){u32 t;if(Amd)return 0;t=mtrr(p);return t==mtrr(p+0x1FF000)?t<<3:0;}   /* Intel: as the MTRRs say, uncached where they disagree */

static int own_tables(void)       /* the Shield's own view: physical memory at 0, its own memory where PawOS has it too */
{
    u64*p4=take(4096),*p3=take(4096),*p2=take(GIGS*4096),*t,*g,va; u32 k; u8 x[10]; u16 cs,l; u8*b;
    if(!p4||!p3||!p2) return 0;
    p4[0]=apa(p3)|3; for(k=0;k<GIGS;k++)p3[k]=apa(p2+512*k)|3;
    for(k=0;k<GIGS*512;k++) if(!(((u64)k<<21)>>Width)) p2[k]=((u64)k<<21)|0x83;
    for(va=(u64)Arena;va<(u64)Arena+ArenaSize;va+=4096){
        if(!(t=step(p4,(va>>39)&511))||!(t=step(t,(va>>30)&511))||!(t=step(t,(va>>21)&511))) return 0;
        t[(va>>12)&511]=(ArenaPa+(va-(u64)Arena))|3;
    }
    HostCr3=apa(p4);
    asm volatile("sgdt %0":"=m"(x)); asm volatile("mov %%cs,%0":"=r"(cs));
    Gdt=(u64)take(4096); g=take(4096); Idt=(u64)g; if(!Gdt||!g) return 0;
    l=*(u16*)x; b=*(u8**)(x+2); for(k=0;k<=l&&k<4096;k++)((u8*)Gdt)[k]=b[k];
    for(k=0;k<256;k++){
        va=(u64)in_copy(k==2?ADDR(ShieldNmi):ADDR(ShieldTrouble));
        g[2*k]=(va&0xFFFF)|((u64)cs<<16)|(0x8EULL<<40)|((va>>16&0xFFFF)<<48);g[2*k+1]=va>>32;
    }
    return 1;
}
static void kernel_text(u64*start,u64*len)
{
    UNICODE_STRING n; u8*b,*s; u32 pe,k; u16 cnt;
    RtlInitUnicodeString(&n,L"KeBugCheckEx"); b=(u8*)((u64)MmGetSystemRoutineAddress(&n)&~0xFFFULL);
    while(*(u16*)b!=0x5A4D||*(u32*)(b+0x3C)>0x1000||*(u32*)(b+*(u32*)(b+0x3C))!=0x4550) b-=4096;
    pe=*(u32*)(b+0x3C); cnt=*(u16*)(b+pe+6); s=b+pe+24+*(u16*)(b+pe+20); *start=*len=0;
    for(k=0;k<cnt;k++,s+=40) if(!__builtin_memcmp(s,".text\0",6)){*start=(u64)b+*(u32*)(s+12);*len=*(u32*)(s+8);}
}

/* Writes down how it went, for people and for "Test this PC": Services\PawShield\Now */
static WCHAR KeyName[260],NowName[260]; static char Story[512]; static u32 Told,Reason;
static void tell(u32 reason,const char*fmt,u64 a,u64 b)
{
    int n=_snprintf(Story+Told,sizeof(Story)-1-Told,fmt,a,b); if(n<0) n=0;
    Reason=reason;
    DbgPrint("[SHIELD] %s\n",Story+Told); say("[SHIELD] ");say(Story+Told);say("\r\n"); Told+=n;
}
static void set(HANDLE h,PCWSTR name,ULONG type,void*d,ULONG l){UNICODE_STRING n;RtlInitUnicodeString(&n,name);ZwSetValueKey(h,&n,0,type,d,l);}
static HANDLE key(PCWSTR name,ULONG how)
{
    UNICODE_STRING n; OBJECT_ATTRIBUTES o; HANDLE h;
    RtlInitUnicodeString(&n,name); InitializeObjectAttributes(&o,&n,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE,0,0);
    return NT_SUCCESS(ZwCreateKey(&h,KEY_ALL_ACCESS,&o,0,0,how,0))?h:0;
}
static void write_report(ULONG up)
{
    HANDLE h; static WCHAR w[512]; ULONG k,one=1,was=0;
    for(k=0;k<511&&Story[k];k++) w[k]=Story[k];
    w[k]=0;
    if((h=key(NowName,REG_OPTION_VOLATILE))){set(h,L"Report",REG_SZ,w,(k+1)*2);set(h,L"Reason",REG_DWORD,&Reason,4);set(h,L"Up",REG_DWORD,&up,4);ZwClose(h);}
    if(up) was=1;
    if(was&&(h=key(KeyName,0))){set(h,L"WasUp",REG_DWORD,&one,4);ZwClose(h);}
}
static ULONG read_number(PCWSTR key,PCWSTR name,ULONG def)
{
    UNICODE_STRING n; OBJECT_ATTRIBUTES o; HANDLE h; u64 buf[8]; ULONG l; KEY_VALUE_PARTIAL_INFORMATION*i=(void*)buf;
    RtlInitUnicodeString(&n,key); InitializeObjectAttributes(&o,&n,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE,0,0);
    if(!NT_SUCCESS(ZwOpenKey(&h,KEY_READ,&o))) return def;
    RtlInitUnicodeString(&n,name);
    if(NT_SUCCESS(ZwQueryValueKey(h,&n,KeyValuePartialInformation,i,sizeof(buf),&l))&&i->Type==REG_DWORD) def=*(ULONG*)i->Data;
    ZwClose(h); return def;
}
static int started_with(PCWSTR word,ULONG len)      /* is that word among the start options? */
{
    UNICODE_STRING n; OBJECT_ATTRIBUTES o; HANDLE h; static u64 buf[140]; ULONG l,k; int r=0; WCHAR*w; KEY_VALUE_PARTIAL_INFORMATION*i=(void*)buf;
    RtlInitUnicodeString(&n,L"\\Registry\\Machine\\System\\CurrentControlSet\\Control"); InitializeObjectAttributes(&o,&n,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE,0,0);
    if(!NT_SUCCESS(ZwOpenKey(&h,KEY_READ,&o))) return 0;
    RtlInitUnicodeString(&n,L"SystemStartOptions");
    if(NT_SUCCESS(ZwQueryValueKey(h,&n,KeyValuePartialInformation,i,sizeof(buf)-2,&l))){
        w=(WCHAR*)i->Data; for(k=0;k+len<=i->DataLength/2;k++) if(!_wcsnicmp(w+k,word,len)) r=1;
    }
    ZwClose(h); return r;
}

/* The marker file. The registry can't be written yet when this driver starts, a file can.
   Trying: a start with the Shield is under way. Found at the next start, it means that one didn't end well. */
static struct { u8 Trying,Failed,Pad[14]; } Mark;
static int mark(int write)
{
    UNICODE_STRING n; OBJECT_ATTRIBUTES o; IO_STATUS_BLOCK io; HANDLE h; LARGE_INTEGER z; NTSTATUS st; z.QuadPart=0;
    RtlInitUnicodeString(&n,L"\\SystemRoot\\System32\\config\\shield.dat"); InitializeObjectAttributes(&o,&n,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE,0,0);
    st=ZwCreateFile(&h,write?GENERIC_WRITE|SYNCHRONIZE:GENERIC_READ|SYNCHRONIZE,&o,&io,0,FILE_ATTRIBUTE_NORMAL,FILE_SHARE_READ,write?FILE_OPEN_IF:FILE_OPEN,
                    FILE_SYNCHRONOUS_IO_NONALERT|FILE_NON_DIRECTORY_FILE|FILE_WRITE_THROUGH,0,0);
    if(!NT_SUCCESS(st)) return 0;
    if(write){st=ZwWriteFile(h,0,0,0,&io,&Mark,sizeof(Mark),&z,0);ZwFlushBuffersFile(h,&io);}
    else {st=ZwReadFile(h,0,0,0,&io,&Mark,sizeof(Mark),&z,0);if(!NT_SUCCESS(st)||io.Information!=sizeof(Mark))RtlZeroMemory(&Mark,sizeof(Mark));}
    ZwClose(h); return NT_SUCCESS(st);
}

/* The note for FreeLoader, see sdk/include/reactos/shieldnote.h: may the Shield start before the other drivers next time?
   Only Btrfs has a place for it. Elsewhere this fails, and the Shield goes on starting a little later. */
static void note(ULONG ready)
{
    UNICODE_STRING n; OBJECT_ATTRIBUTES o; IO_STATUS_BLOCK io; HANDLE h; NTSTATUS st;
    RtlInitUnicodeString(&n,L"\\SystemRoot\\System32\\config\\shield.dat"); InitializeObjectAttributes(&o,&n,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE,0,0);
    st=ZwCreateFile(&h,GENERIC_READ|SYNCHRONIZE,&o,&io,0,FILE_ATTRIBUTE_NORMAL,FILE_SHARE_READ|FILE_SHARE_WRITE,FILE_OPEN,FILE_SYNCHRONOUS_IO_NONALERT|FILE_NON_DIRECTORY_FILE,0,0);
    if(!NT_SUCCESS(st)) return;
    st=ZwFsControlFile(h,0,0,0,&io,FSCTL_BTRFS_SET_SHIELD,&ready,sizeof(ready),0,0); ZwClose(h);
    DbgPrint("[SHIELD] note for the loader: %lu, %08lx\n",ready,st);
}

/* Is this the one try that a fresh update gets? Then it runs from another tree than the default one. */
static int trial(void)
{
    UNICODE_STRING n; OBJECT_ATTRIBUTES o; IO_STATUS_BLOCK io; HANDLE h; NTSTATUS st; u64 tree[2]={0,0};      /* the one in use, the default */
    RtlInitUnicodeString(&n,L"\\SystemRoot"); InitializeObjectAttributes(&o,&n,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE,0,0);
    st=ZwCreateFile(&h,FILE_READ_ATTRIBUTES|SYNCHRONIZE,&o,&io,0,0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,FILE_OPEN,FILE_SYNCHRONOUS_IO_NONALERT|FILE_DIRECTORY_FILE,0,0);
    if(!NT_SUCCESS(st)) return 0;
    st=ZwFsControlFile(h,0,0,0,&io,FSCTL_BTRFS_GET_DEFAULT_SUBVOL,0,0,tree,sizeof(tree)); ZwClose(h);
    return NT_SUCCESS(st)&&tree[0]!=tree[1];
}

/* A processor that gets stuck on its way in would leave a black screen. Another one watches, and starts the PC again. */
static volatile LONG Step,Watching,Enough;
static void watch(void*x)
{
    LONG s,seen=-1; ULONG n=0; (void)x;
    while(!Enough){                                       /* at ordinary priority: both have to take turns on a processor for a moment */
        s=Step; if(s!=seen){ KeSetSystemAffinityThread((KAFFINITY)(s?1:2)); seen=s; n=0; Watching=s; }   /* never on the one that goes in */
        KeStallExecutionProcessor(500);
        if(++n>20000) restart("a processor got stuck",s,0);          /* 10 seconds */
    }
    KeRevertToUserAffinityThread(); PsTerminateSystemThread(0);
}

static KEVENT Ready; static BOOLEAN Up,Early;
static u64 question(u64 a,u64 b,u64 c){return Amd?AskAmd(a,b,c):AskIntel(a,b,c);}
static int raise_all(void)
{
    u32 q[4],c,n=0,k; u64 s,l,p; int ok=1,r; HANDLE h; KAFFINITY act=KeQueryActiveProcessors(); KIRQL irql; VCPU*v; u8*zero; const char*no;
    for(;act;act&=act-1) n++;
    if(n>MAXCPU){tell(SHIELD_NO_ROOM,"more processors than the Shield can count (%I64u)",n,0);return 0;}
    cpuid(0,0,q); Amd=q[1]==0x68747541||q[1]==0x6F677948;              /* "Auth"enticAMD, "Hygo"nGenuine */
    cpuid(1,0,q); if(q[2]>>31){ cpuid(0x40000000,0,q); if(q[1]==SHIELD_NAME_B&&q[2]==SHIELD_NAME_C){tell(SHIELD_TAKEN,"already up",0,0);return 0;} }
    cpuid(0x80000000,0,q); Width=36; if(q[0]>=0x80000008){cpuid(0x80000008,0,q);Width=q[0]&0xFF;}
    no=Amd?svm_missing():vmx_missing();
    if(no){cpuid(1,0,q);if(Why==SHIELD_NO_CHIP&&q[2]>>31)Why=SHIELD_TAKEN;tell(Why,no,0,0);return 0;}   /* PawOS in a virtual PC */
    ArenaSize=(2*GIGS+POOL+64)*4096ULL+ImageSize+n*(16384+8192ULL); Arena=grab(ArenaSize); zero=grab(4096);
    if(!Arena||!zero){tell(SHIELD_NO_ROOM,"not enough memory in one piece",0,0);goto no;}
    ArenaPa=pa(Arena); ZeroPa=pa(zero);
    Image=take((ImageSize+4095)&~4095);Map4=take(4096);Map3=take(4096);Map2=take(GIGS*4096);Pool=take(POOL*4096);Bits=take(8192);
    if(!Image||!Map4||!Map3||!Map2||!Pool||!Bits||!own_tables()){tell(SHIELD_NO_ROOM,"the Shield's own memory is too small",0,0);goto no;}
    Map4[0]=apa(Map3)|7; for(k=0;k<GIGS;k++)Map3[k]=apa(Map2+512*k)|7;
    Map4Pa=apa(Map4);Map2Pa=apa(Map2);BitsPa=apa(Bits);PoolPa=apa(Pool);
    if(!(Amd?svm_prepare():vmx_prepare())){tell(SHIELD_NO_ROOM,"the memory map has too many pieces",0,0);goto no;}
    for(c=0;c<n;c++){ v=&Vcpu[c]; v->cpu=c; v->ctl=take(4096);v->host=take(4096);v->stack=take(16384);
        if(!v->ctl||!v->host||!v->stack){tell(SHIELD_NO_ROOM,"the Shield's own memory is too small",0,0);goto no;}
        v->ctl_pa=apa(v->ctl); v->host_pa=apa(v->host); v->cr3=HostCr3; v->back=(u64)ADDR(ShieldInside);
        *(u16*)v->gdtr=4095;*(u64*)(v->gdtr+2)=Gdt;*(u16*)v->idtr=4095;*(u64*)(v->idtr+2)=Idt; }
    for(k=0;k<ImageSize;k++){                              /* the Shield runs from this copy, which gets hidden */
        if(!(k&4095)&&!MmIsAddressValid(Start+k)){k+=4095;continue;}     /* the kernel takes a driver's start-up part away afterwards */
        Image[k]=Start[k];
    }
    Watching=-1; Step=0; Enough=0;
    if(n>1&&NT_SUCCESS(PsCreateSystemThread(&h,THREAD_ALL_ACCESS,0,0,0,(PKSTART_ROUTINE)watch,0))) ZwClose(h); else Watching=-2;
    for(c=0;c<n;c++){
        if(Watching!=-2){ LARGE_INTEGER t; t.QuadPart=-10000; Step=c; for(k=0;Watching!=(LONG)c&&k<2000;k++)KeDelayExecutionThread(KernelMode,FALSE,&t); }   /* first it has to leave the processor that is next */
        KeSetSystemAffinityThread((KAFFINITY)1<<c);
#ifdef SHIELD_HANG
        if(c+1==SHIELD_HANG) for(;;) asm volatile("cli;hlt");        /* test: a processor that gets stuck */
#endif
        KeRaiseIrql(DISPATCH_LEVEL,&irql); v=in_copy(&Vcpu[c]); r=Amd?svm_raise(v):vmx_raise(v); KeLowerIrql(irql);
        if(r){ Enough=1; KeRevertToUserAffinityThread(); tell(SHIELD_REFUSED,"processor %I64u refused (%I64u)",c,r); if(c)goto stay; goto no; }
        if(question(CALL_HELLO,0,0)!=SHIELD_MAGIC) ok=0;
    }
    tell(SHIELD_HALF,"%I64u processors inside, ",n,0);
    ok&=(int)question(CALL_LOCK,0,0);
    kernel_text(&s,&l); if(!l) ok=0;
    for(p=s;p<s+(l&~0xFFFULL);p+=4096) ok&=(int)question(CALL_SEAL,pa((void*)p)&~0xFFFULL,1);
    Enough=1;
    for(c=0;c<n;c++){KeSetSystemAffinityThread((KAFFINITY)1<<c);question(CALL_FLUSH,0,0);}
    KeRevertToUserAffinityThread();
    tell(ok?SHIELD_UP:SHIELD_HALF,ok?"own memory hidden, %I64u KB of kernel code sealed":"but not everything could be sealed",l>>10,0);
    return ok;
stay: return 0;                 /* some processors are inside and stay there, nothing is sealed: harmless */
no: if(zero) MmFreeContiguousMemory(zero);
    if(Arena) MmFreeContiguousMemory(Arena);
    return 0;
}

/* Who wants to be sealed: see pawseal.h. Kept in a list, because drivers ask before the Shield is up */
static struct { u8*Base; u32 Gates; } Ask[16]; static volatile LONG Asked;
static u32 seal_part(u8*b,int gates,int*ok)        /* KB that got sealed */
{
    u32 pe=*(u32*)(b+0x3C),k,f,p,kb=0; u16 cnt=*(u16*)(b+pe+6); u8*s=b+pe+24+*(u16*)(b+pe+20),*q,*end;
    for(k=0;k<cnt;k++,s+=40){
        f=*(u32*)(s+36);                                            /* 0x02000000 thrown away, 0x80000000 writable */
        if(gates){ if(__builtin_memcmp(s,PAWSEAL_SECTION,8)) continue; }
        else if((f&0x02000000)||!__builtin_memcmp(s,"PAGE",4)||!__builtin_memcmp(s,"INIT",4)||
                ((f&0x80000000)&&__builtin_memcmp(s,".idata\0",8))) continue;
        q=b+*(u32*)(s+12); end=q+*(u32*)(s+8);
        for(;q<end;q+=4096){ p=MmIsAddressValid(q)&&(u32)question(CALL_SEAL,pa(q)&~0xFFFULL,1); if(p) kb+=4; else *ok=0; }
    }
    return kb;
}
static void flush_all(void)
{
    u32 c; for(c=0;c<MAXCPU&&(KeQueryActiveProcessors()>>c);c++){KeSetSystemAffinityThread((KAFFINITY)1<<c);question(CALL_FLUSH,0,0);}
    KeRevertToUserAffinityThread();
}
static void seal_asked(void)                       /* twice does no harm */
{
    LONG k,n=Asked; u32 kb=0; int ok=1; PVOID kernel; UNICODE_STRING name;
    if(!Up||n<=0) return;
    RtlInitUnicodeString(&name,L"KeBugCheckEx"); RtlPcToFileHeader(MmGetSystemRoutineAddress(&name),&kernel);
    for(k=0;k<n&&k<16;k++) if(Ask[k].Base){ kb+=seal_part(Ask[k].Base,0,&ok); if(Ask[k].Gates&&kernel) kb+=seal_part(kernel,1,&ok); }
    flush_all();
    DbgPrint("[SHIELD] sealed %lu KB for drivers that asked%s\n",kb,ok?"":", but not everything");
}
static VOID NTAPI asked(PVOID x,PVOID who,PVOID what)
{
    PVOID base=0; LONG k; (void)x;
    if(KeGetCurrentIrql()!=PASSIVE_LEVEL||!RtlPcToFileHeader(who,&base)||!base) return;      /* not inside a driver */
    k=InterlockedIncrement(&Asked)-1; if(k>=16){InterlockedDecrement(&Asked);return;}
    Ask[k].Gates=what==(PVOID)PAWSEAL_ME_AND_GATES; __sync_synchronize(); Ask[k].Base=base;
    seal_asked();
}
static void listen(void)
{
    UNICODE_STRING n; OBJECT_ATTRIBUTES o; PCALLBACK_OBJECT c;
    RtlInitUnicodeString(&n,PAWSEAL_CALLBACK_NAME); InitializeObjectAttributes(&o,&n,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE|OBJ_PERMANENT,0,0);
    if(NT_SUCCESS(ExCreateCallback(&c,&o,TRUE,TRUE))) ExRegisterCallback(c,asked,0);
}

static void NTAPI work(void*x)
{
    (void)x; Up=(BOOLEAN)raise_all(); KeSetEvent(&Ready,0,FALSE); PsTerminateSystemThread(0);
}
static void go(void)               /* on a thread of its own: it moves from processor to processor */
{
    HANDLE h; KeInitializeEvent(&Ready,NotificationEvent,FALSE);
    if(!NT_SUCCESS(PsCreateSystemThread(&h,THREAD_ALL_ACCESS,0,0,0,(PKSTART_ROUTINE)work,0))){tell(SHIELD_NO_ROOM,"no thread for it",0,0);return;}
    ZwClose(h); KeWaitForSingleObject(&Ready,Executive,KernelMode,FALSE,0);
}
/* A PC that still runs after a minute and a half is fine with the Shield */
static void fine(void){Mark.Trying=0; Mark.Failed=0; mark(1); note(1);}
static void NTAPI settle(void*x)
{
    LARGE_INTEGER t; (void)x; t.QuadPart=-90*10000000LL; KeDelayExecutionThread(KernelMode,FALSE,&t);
    fine(); PsTerminateSystemThread(0);
}
static DRIVER_DISPATCH dispatch;
static NTSTATUS NTAPI dispatch(PDEVICE_OBJECT d,PIRP i)
{
    (void)d;
    /* Switched off or restarted properly within that time: that's no failure either */
    if(IoGetCurrentIrpStackLocation(i)->MajorFunction==IRP_MJ_SHUTDOWN&&Mark.Trying){Mark.Trying=0;mark(1);if(Early)note(1);}
    i->IoStatus.Status=STATUS_SUCCESS;i->IoStatus.Information=0;IoCompleteRequest(i,IO_NO_INCREMENT);return STATUS_SUCCESS;
}
static int left_out(void)          /* does somebody, or the moment, not want it? */
{
    if(InitSafeBootMode) tell(SHIELD_SAFE_MODE,"left out: Safe Mode",0,0);
    else if(started_with(L"NOSHIELD",8)) tell(SHIELD_MENU,"left out: chosen in the startup menu",0,0);
    else if((read_number(L"\\Registry\\Machine\\System\\Setup",L"SystemSetupInProgress",0)||started_with(L"MININT",6))&&!started_with(L"TRYSHIELD",9))
        tell(SHIELD_SETUP,"left out: Setup is still at work, or PawOS runs from a disc",0,0);   /* a failure can't be written down there: it would come back at every start */
    else if(!read_number(KeyName,L"Enabled",1)) tell(SHIELD_SWITCHED_OFF,"left out: switched off",0,0);
    else return 0;
    return 1;
}
/* Called once the other drivers are there, and with them the drive */
static VOID NTAPI later(PDRIVER_OBJECT d,PVOID x,ULONG count)
{
    HANDLE h; PDEVICE_OBJECT dev; u32 k; int failed=started_with(L"SHIELDFAILED",12); (void)count;
    mark(0);
    if(!Early&&!x){
        if(trial()){ Mark.Trying=Mark.Failed=0; mark(1); tell(SHIELD_SETUP,"left out: this start decides about the update, it comes up at the next one",0,0); }   /* else trouble with the Shield alone would take the whole update back */
        else if(failed||Mark.Trying){ Mark.Trying=0; if(Mark.Failed<255)Mark.Failed++; mark(1); tell(SHIELD_LAST_FAILED,"left out: the last start with it didn't end well (%I64u)",Mark.Failed,0); }
        else if(Mark.Failed>=2) tell(SHIELD_FAILED_TWICE,"left out: it failed twice. Delete System32\\config\\shield.dat to try again",0,0);
        else { Mark.Trying=1; mark(1); go(); seal_asked(); if(!Up){Mark.Trying=0; mark(1);} }
    }
    if(Up){
        Mark.Trying=1;             /* early: FreeLoader has written it down already */
        if(NT_SUCCESS(IoCreateDevice(d,0,0,FILE_DEVICE_UNKNOWN,0,FALSE,&dev))){
            for(k=0;k<=IRP_MJ_MAXIMUM_FUNCTION;k++)d->MajorFunction[k]=dispatch;
            dev->Flags&=~DO_DEVICE_INITIALIZING; IoRegisterShutdownNotification(dev);
        }
        if(NT_SUCCESS(PsCreateSystemThread(&h,THREAD_ALL_ACCESS,0,0,0,(PKSTART_ROUTINE)settle,0))) ZwClose(h);
    } else if(Reason!=SHIELD_SAFE_MODE&&Reason!=SHIELD_MENU) note(0);     /* it has to prove itself anew. (FreeLoader left the note alone for those two) */
    write_report(Up);
}
NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT d,PUNICODE_STRING r)
{
    u32 k,n=r->Length/2; int out; static const WCHAR par[]=L"\\Parameters",now[]=L"\\Now";
    Start=d->DriverStart; ImageSize=d->DriverSize;
    if(n>200) return STATUS_NAME_TOO_LONG;
    for(k=0;k<n;k++)KeyName[k]=NowName[k]=r->Buffer[k];
    for(k=0;k<sizeof(par)/2;k++)KeyName[n+k]=par[k];
    for(k=0;k<sizeof(now)/2;k++)NowName[n+k]=now[k];
    /* From here on always "success": PawOS starts with or without the Shield. And no unload routine: a shield that can be unloaded isn't one */
    out=left_out(); listen();
    if(!out&&started_with(L"SHIELDEARLY",11)){ Early=TRUE; go(); }
    write_report(Up);
    IoRegisterDriverReinitialization(d,later,out?(PVOID)1:0);
    return STATUS_SUCCESS;
}
