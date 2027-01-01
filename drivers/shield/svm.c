/* PawOS Shield, AMD's half (AMD-V, "SVM"). Included by shield.c. GPL-2.0-or-later */
#define C32(o) (*(volatile u32*)(v->ctl+(o)))
#define C64(o) (*(volatile u64*)(v->ctl+(o)))
#define C16(o) (*(volatile u16*)(v->ctl+(o)))
#define C8(o)  (*(volatile u8*)(v->ctl+(o)))
#define S_RIP 0x578
#define S_RAX 0x5F8
INSIDE void svm_inject(VCPU*v,u32 vec,int haserr,u32 err){C64(0xA8)=vec|(3<<8)|(haserr?1<<11:0)|(1ULL<<31)|((u64)err<<32);}
INSIDE void svm_next(VCPU*v,u32 len){C64(S_RIP)=(HasNrip&&C64(0xC8))?C64(0xC8):C64(S_RIP)+len;C64(0x68)&=~1ULL;}
void SvmExit(REGS*r,VCPU*v)
{
    u64 code=C64(0x70),ev=C64(0x88),x; u32 m;
    C32(0x5C)=0; C64(0xA8)=0; r->rax=C64(S_RAX);
    if(ev&(1ULL<<31)) C64(0xA8)=ev;            /* an interrupt was on its way in: deliver it again */
    switch(code){
    case 0x72: who(r,C64(0x548)); svm_next(v,2); break;
    case 0x7C:                                 /* RDMSR, WRMSR */
        m=(u32)r->rcx;
        if(C64(0x78)&1){
            x=(u32)r->rax|(r->rdx<<32);
            if(m!=0xC0000080){svm_inject(v,13,1,0);break;}
            C64(0x4D0)=x|0x1000;
        }else{
            x=m==0xC0000080?C64(0x4D0)&~0x1000ULL:m==0xC0010114?0x10:0;
            r->rax=(u32)x; r->rdx=x>>32;
        }
        svm_next(v,2); break;
    case 0x81:                                 /* VMMCALL */
        if(C8(0x4CB)){svm_inject(v,6,0,0);break;}
        r->rax=ask(r); C32(0x5C)=1; svm_next(v,3); break;
    case 0x400:                                /* a page the Shield watches */
        x=C64(0x80); if(grow(x)) break;
        if(C64(0x78)&2) stopped(x,C64(S_RIP)); else {say("\r\n[SHIELD] no such memory ");hex(x);say("\r\n");}
        if((C64(0x78)&2)&&test_skip(C64(0x550),C64(S_RIP))) svm_next(v,2); else svm_inject(v,13,1,0);
        break;
    case 0x80: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: svm_inject(v,6,0,0); break;
    default: restart("can't go on, exit",code,C64(S_RIP));
    }
    C64(S_RAX)=r->rax;
}
static const char*svm_missing(void)
{
    u32 q[4];
    cpuid(0x80000000,0,q); if(q[0]<0x8000000A) return Why=SHIELD_NO_CHIP,"this processor has no AMD-V";
    cpuid(0x80000001,0,q); if(!(q[2]&4)) return Why=SHIELD_NO_CHIP,"this processor has no AMD-V, or something else uses it";
    if(rdmsr(0xC0010114)&0x10) return Why=SHIELD_BIOS_OFF,"AMD-V is switched off in the BIOS";
    cpuid(0x8000000A,0,q); if(!(q[3]&1)) return Why=SHIELD_NO_CHIP,"this processor has no nested paging";
    HasNrip=q[3]&8; return 0;
}
static int svm_prepare(void)
{
    u32 k; Wb=0;
    for(k=0;k<GIGS*512;k++) if(!(((u64)k<<21)>>Width)) Map2[k]=((u64)k<<21)|BIG|7;
    Bits[0x800+0x80/4]|=3;                                   /* EFER */
    Bits[0x1000+0x114/4]|=3; Bits[0x1000+0x117/4]|=3<<6;     /* VM_CR, VM_HSAVE_PA */
    return 1;
}
static void svm_seg(VCPU*v,u32 off,u16 sel,u64 gdt)
{
    u8*d=(u8*)(gdt+(sel&~7)); u32 lim;
    C16(off)=sel;
    if(!(sel&~3)) return;
    asm volatile("lsl %1,%0":"=r"(lim):"r"((u32)sel):"cc");
    C16(off+2)=d[5]|((d[6]&0xF0)<<4); C32(off+4)=lim;
    C64(off+8)=d[2]|(d[3]<<8)|((u64)d[4]<<16)|((u64)d[7]<<24);
}
static int svm_raise(VCPU*v)
{
    struct{u16 l;u64 b;}__attribute__((packed)) g,i; u16 s; u64 x;
    asm volatile("sgdt %0":"=m"(g)); asm volatile("sidt %0":"=m"(i));
    asm volatile("mov %%es,%0":"=r"(s)); svm_seg(v,0x400,s,g.b);
    asm volatile("mov %%cs,%0":"=r"(s)); svm_seg(v,0x410,s,g.b);
    asm volatile("mov %%ss,%0":"=r"(s)); svm_seg(v,0x420,s,g.b);
    asm volatile("mov %%ds,%0":"=r"(s)); svm_seg(v,0x430,s,g.b);
    C32(0x464)=g.l;C64(0x468)=g.b;C32(0x484)=i.l;C64(0x488)=i.b;
    wrmsr(0xC0000080,rdmsr(0xC0000080)|0x1000);
    wrmsr(0xC0010117,v->host_pa);
    C32(0x0C)=(1u<<18)|(1u<<28)|(1u<<31); C32(0x10)=0x7F;    /* CPUID, MSRs, shutdown; all of SVM's own instructions */
    C64(0x48)=BitsPa; C32(0x58)=1; C32(0x5C)=1; C64(0x90)=1; C64(0xB0)=Map4Pa;
    C64(0x4D0)=rdmsr(0xC0000080);
    asm volatile("mov %%cr4,%0":"=r"(x));C64(0x548)=x; asm volatile("mov %%cr3,%0":"=r"(x));C64(0x550)=x;
    asm volatile("mov %%cr0,%0":"=r"(x));C64(0x558)=x; asm volatile("mov %%dr7,%0":"=r"(x));C64(0x560)=x;
    asm volatile("mov %%dr6,%0":"=r"(x));C64(0x568)=x; asm volatile("mov %%cr2,%0":"=r"(x));C64(0x640)=x;
    C64(0x668)=rdmsr(0x277);
    return ((int(*)(void*,u64,void*,void*))in_copy(ADDR(SvmLaunch)))(v->ctl,v->ctl_pa,v->stack+16384,v);   /* returns INSIDE */
}
