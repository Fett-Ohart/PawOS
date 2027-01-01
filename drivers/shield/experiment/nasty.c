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
asm(".globl ask\nask: vmmcall\n ret\n");
asm(".globl poke\npoke: mov %dl,%al\n mov %al,(%rcx)\n ret\n");
NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT d,PUNICODE_STRING r)
{
    UNICODE_STRING n; volatile unsigned char*p,*m; unsigned char o,now; (void)d;(void)r;
    RtlInitUnicodeString(&n,L"KeBugCheckEx"); p=MmGetSystemRoutineAddress(&n);
    m=MmMapIoSpace(MmGetPhysicalAddress((void*)p),16,MmCached); if(!m){LOG("[NASTY] no mapping\r\n");return STATUS_UNSUCCESSFUL;}
    o=*p; poke(m,0xC3); now=*p;
    LOG("[NASTY] kernel byte was %02x, I wrote c3, now it's %02x: %s\r\n",o,now,now==0xC3?"I GOT IN":"I was STOPPED");
    if(now!=o) poke(m,o);
    {int q[4]; asm volatile("cpuid":"=a"(q[0]),"=b"(q[1]),"=c"(q[2]),"=d"(q[3]):"a"(0x40000000),"c"(0)); if(q[1]==0x4F776150){   /* the shield is up: go for its own memory */
        PHYSICAL_ADDRESS a; volatile unsigned char*s; unsigned long long k,z=0,size=4*1024*1024; a.QuadPart=ask(0x50415706ULL);
        s=MmMapIoSpace(a,size,MmCached); if(!s) LOG("[NASTY] no mapping of the shield\r\n"); else {
            for(k=0;k<size;k++) z+=s[k]!=0;
            poke(s+0x1000,0xCC); LOG("[NASTY] looked through 4 MB of the shield: %u bytes that aren't zero; after writing: %02x\r\n",(unsigned)z,s[0x1000]);
            MmUnmapIoSpace((void*)s,size);}
    }}
    MmUnmapIoSpace((void*)m,16); return STATUS_UNSUCCESSFUL;
}
