/* Harmless stand-in for a rootkit: tries to change one byte of the kernel's code, puts it back if that worked. */
#include <ntddk.h>
typedef unsigned char u8; typedef unsigned short u16;
static inline void outb(u16 p,u8 b){asm volatile("outb %0,%1"::"a"(b),"Nd"(p));}
static inline u8 inb(u16 p){u8 b;asm volatile("inb %1,%0":"=a"(b):"Nd"(p));return b;}
/* The shield's own voice: straight to the serial port, calls nothing in PawOS */
static void say(const char*s){for(;*s;s++){int n=100000;while(!(inb(0x3FD)&0x20)&&n--);outb(0x3F8,*s);}}
int _snprintf(char*,size_t,const char*,...);
#define LOG(...) do{char b_[160];_snprintf(b_,159,__VA_ARGS__);b_[159]=0;say(b_);}while(0)
void poke(volatile unsigned char*,unsigned char);
unsigned long long ask(unsigned long long);
asm(".globl ask\nask: vmmcall\n ret\n.globl ask2\nask2: vmcall\n ret\n");
unsigned long long ask2(unsigned long long);
asm(".globl poke\npoke: mov %dl,%al\n mov %al,(%rcx)\n ret\n");
/* Tries to change one byte there, through another address for the same memory, and puts it back */
static void try_it(const char*what,volatile unsigned char*p)
{
    volatile unsigned char*m=MmMapIoSpace(MmGetPhysicalAddress((void*)p),16,MmCached); unsigned char o=*p,now;
    if(!m) return;
    poke(m,o^1); now=*p; LOG("[NASTY] %s: %s\r\n",what,now==o?"I was STOPPED":"I GOT IN"); if(now!=o) poke(m,o); MmUnmapIoSpace((void*)m,16);
}
static unsigned char*part(unsigned char*b,const char*name)
{
    unsigned pe=*(unsigned*)(b+0x3C),k; unsigned char*s=b+pe+24+*(u16*)(b+pe+20);
    for(k=0;k<*(u16*)(b+pe+6);k++,s+=40) if(!__builtin_memcmp(s,name,8)) return b+*(unsigned*)(s+12);
    return 0;
}
PVOID NTAPI RtlPcToFileHeader(PVOID,PVOID*);
static void paw_guard(void)
{
    UNICODE_STRING n; PFILE_OBJECT f; PDEVICE_OBJECT d; PVOID k=0; unsigned char*b,*q;
    RtlInitUnicodeString(&n,L"\\Device\\PawGuard"); if(!NT_SUCCESS(IoGetDeviceObjectPointer(&n,FILE_READ_ATTRIBUTES,&f,&d))){LOG("[NASTY] no Paw Guard here\r\n");return;}
    b=d->DriverObject->DriverStart; ObDereferenceObject(f);
    if((q=part(b,".text\0\0\0"))) try_it("Paw Guard's code",q);
    if((q=part(b,".rdata\0\0"))) try_it("Paw Guard's constants",q);
    if((q=part(b,".idata\0\0"))) try_it("Paw Guard's list of functions",q);
    if((q=part(b,".data\0\0\0"))) try_it("Paw Guard's variables (not sealed)",q);
    RtlInitUnicodeString(&n,L"KeBugCheckEx"); RtlPcToFileHeader(MmGetSystemRoutineAddress(&n),&k);
    if(k&&(q=part(k,"PAWSEAL\0"))) try_it("the kernel's pointer to Paw Guard",q);
}
static NTSTATUS attack(void)
{
    UNICODE_STRING n; volatile unsigned char*p,*m; unsigned char o,now;
    RtlInitUnicodeString(&n,L"KeBugCheckEx"); p=MmGetSystemRoutineAddress(&n);
    m=MmMapIoSpace(MmGetPhysicalAddress((void*)p),16,MmCached); if(!m){LOG("[NASTY] no mapping\r\n");return STATUS_UNSUCCESSFUL;}
    o=*p; poke(m,0xC3); now=*p;
    LOG("[NASTY] kernel byte was %02x, I wrote c3, now it's %02x: %s\r\n",o,now,now==0xC3?"I GOT IN":"I was STOPPED");
    if(now!=o) poke(m,o);
    {int q[4]; asm volatile("cpuid":"=a"(q[0]),"=b"(q[1]),"=c"(q[2]),"=d"(q[3]):"a"(0x40000000),"c"(0)); if(q[1]==0x4F776150){   /* the shield is up: go for its own memory */
        PHYSICAL_ADDRESS a; volatile unsigned char*s; unsigned long long k,z=0,size=4*1024*1024; int w[4]; asm volatile("cpuid":"=a"(w[0]),"=b"(w[1]),"=c"(w[2]),"=d"(w[3]):"a"(0)); a.QuadPart=w[1]==0x756E6547?ask2(0x50415706ULL):ask(0x50415706ULL);
        s=MmMapIoSpace(a,size,MmCached); if(!s) LOG("[NASTY] no mapping of the shield\r\n"); else {
            for(k=0;k<size;k++) z+=s[k]!=0;
            poke(s+0x1000,0xCC); LOG("[NASTY] looked through 4 MB of the shield: %u bytes that aren't zero; after writing: %02x\r\n",(unsigned)z,s[0x1000]);
            MmUnmapIoSpace((void*)s,size);}
    }}
    MmUnmapIoSpace((void*)m,16); return STATUS_UNSUCCESSFUL;
}
#ifdef LATER    /* for a disc where this takes the place of a driver that starts with the system */
static void NTAPI later(void*x){LARGE_INTEGER t;(void)x;t.QuadPart=-20*10000000LL;KeDelayExecutionThread(KernelMode,FALSE,&t);attack();paw_guard();PsTerminateSystemThread(0);}
NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT d,PUNICODE_STRING r)
{HANDLE h;(void)d;(void)r;attack();if(NT_SUCCESS(PsCreateSystemThread(&h,THREAD_ALL_ACCESS,0,0,0,(void*)later,0)))ZwClose(h);return 0;}
#else
NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT d,PUNICODE_STRING r){(void)d;(void)r;attack();paw_guard();return STATUS_UNSUCCESSFUL;}
#endif
