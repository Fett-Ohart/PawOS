/* PawOS Shield, Intel's half (VT-x, "VMX"). Included by shield.c. GPL-2.0-or-later */
INSIDE inline u64 vr(u64 f){u64 x=0;asm volatile("vmread %1,%0":"=rm"(x):"r"(f):"cc");return x;}
INSIDE inline void vw(u64 f,u64 x){asm volatile("vmwrite %1,%0"::"r"(f),"rm"(x):"cc");}
INSIDE void flush_ept(void){struct{u64 a,b;}d={0,0};asm volatile("invept %0,%1"::"m"(d),"r"(2ULL):"cc","memory");}
enum { V_RIP=0x681E,V_INTR=0x4824,V_INJECT=0x4016,V_INJERR=0x4018,V_INJLEN=0x401A };
INSIDE void vmx_inject(u32 vec,int haserr,u32 err){vw(V_INJECT,vec|(3<<8)|(haserr?1<<11:0)|(1u<<31));if(haserr)vw(V_INJERR,err);}
INSIDE void vmx_next(void){vw(V_RIP,vr(V_RIP)+vr(0x440C));vw(V_INTR,vr(V_INTR)&~3ULL);}
void VmxStuck(void){restart("the processor won't go back into PawOS",vr(0x4400),vr(V_RIP));}
INSIDE u64*vmx_reg(REGS*r,u32 n)
{
    switch(n){case 0:return &r->rax;case 1:return &r->rcx;case 2:return &r->rdx;case 3:return &r->rbx;case 5:return &r->rbp;
    case 6:return &r->rsi;case 7:return &r->rdi;case 8:return &r->r8;case 9:return &r->r9;case 10:return &r->r10;case 11:return &r->r11;
    case 12:return &r->r12;case 13:return &r->r13;case 14:return &r->r14;case 15:return &r->r15;}
    return 0;
}
void VmxExit(REGS*r,VCPU*v)
{
    u32 why=(u32)vr(0x4402),m; u64 q=vr(0x6400),x,ev=vr(0x4408),*g;
    if(why>>31&&!v->in){                       /* refused at the very first try: nothing has happened yet, hand everything back */
        say("[SHIELD] refused: ");hex(why);say(" ");hex(q);say("\r\n");
        asm volatile("mov %0,%%ds; mov %1,%%es; mov %2,%%fs; mov %3,%%gs"::"r"((u32)vr(0x806)),"r"((u32)vr(0x800)),"r"((u32)vr(0x808)),"r"((u32)vr(0x80A)));
        wrmsr(0xC0000100,vr(0x680E)); wrmsr(0xC0000101,vr(0x6810));
        wrmsr(0x174,vr(0x482A)); wrmsr(0x175,vr(0x6824)); wrmsr(0x176,vr(0x6826));
        VmxBackOut(v);
    }
    v->in=1;
    if(why>>31) restart("the processor didn't accept PawOS's state",why,q);
    if(ev&(1u<<31)){                           /* an interrupt was on its way in: deliver it again */
        vw(V_INJECT,ev&~(1ULL<<12)); if(ev&(1<<11))vw(V_INJERR,vr(0x440A)); vw(V_INJLEN,vr(0x440C));
    }
    switch(why&0xFFFF){
    case 10: who(r,vr(0x6804)); vmx_next(); break;
    case 13: asm volatile("wbinvd"); vmx_next(); break;                         /* INVD */
    case 18:                                                                    /* VMCALL */
        if((vr(0x4818)>>5)&3){vmx_inject(6,0,0);break;}
        r->rax=ask(r); flush_ept(); vmx_next(); break;
    case 11: case 19: case 20: case 21: case 22: case 23: case 24: case 25: case 26: case 27: case 50: case 53: case 59:
        vmx_inject(6,0,0); break;                                               /* VT-x's own instructions: taken */
    case 28:                                                                    /* a change to CR0.NE or CR4.VMXE */
        g=vmx_reg(r,(q>>8)&15); x=g?*g:vr(0x681C);
        if((q&0x3F)==0){vw(0x6004,x);vw(0x6800,x|0x20);vmx_next();}
        else vmx_inject(13,1,0);
        break;
    case 31: case 32:                                                           /* RDMSR, WRMSR */
        m=(u32)r->rcx;
        if((why&0xFFFF)==31&&m==0x3A){r->rax=1;r->rdx=0;vmx_next();}            /* VT-x: locked, not available */
        else vmx_inject(13,1,0);
        break;
    case 55:                                                                    /* XSETBV */
        x=(u32)r->rax|(r->rdx<<32);
        if((u32)r->rcx||!fine_xcr0(x)){vmx_inject(13,1,0);break;}
        {u64 c;asm volatile("mov %%cr4,%0":"=r"(c));if(!(c&(1<<18)))asm volatile("mov %0,%%cr4"::"r"(c|(1<<18)));}
        asm volatile("xsetbv"::"c"(0),"a"((u32)x),"d"((u32)(x>>32))); vmx_next(); break;
    case 48:                                                                    /* a page the Shield watches */
        x=vr(0x2400); if(grow(x)) break;
        if(q&2) stopped(x,vr(V_RIP)); else {say("\r\n[SHIELD] no such memory ");hex(x);say("\r\n");}
        if((q&2)&&test_skip(vr(0x6802),vr(V_RIP))) vw(V_RIP,vr(V_RIP)+2); else vmx_inject(13,1,0);
        break;
    default: restart(why==2||why==3?"restart":"can't go on, exit",why,vr(V_RIP));
    }
    if(NmiSeen&&!(vr(V_INJECT)>>31&1)&&!(vr(V_INTR)&11)&&__sync_lock_test_and_set(&NmiSeen,0)) vw(V_INJECT,2|(2<<8)|(1u<<31));
}

static const char*vmx_missing(void)
{
    u32 q[4]; u64 x;
    cpuid(1,0,q); if(!(q[2]&(1<<5))) return Why=SHIELD_NO_CHIP,"this processor has no VT-x, or something else uses it";
    x=rdmsr(0x3A); if((x&1)&&!(x&4)) return Why=SHIELD_BIOS_OFF,"VT-x is switched off in the BIOS";
    asm volatile("mov %%cr4,%0":"=r"(x)); if(x&(1<<13)) return Why=SHIELD_TAKEN,"something else already uses VT-x";
    if(!(rdmsr(0x480)>>55&1)) return Why=SHIELD_NO_CHIP,"this processor's VT-x is too old";
    if(!(rdmsr(0x482)>>63)||!(rdmsr(0x48B)>>33&1)) return Why=SHIELD_NO_CHIP,"this processor can't watch memory (EPT)";
    x=rdmsr(0x48C); if(!(x>>6&1)||!(x>>14&1)||!(x>>16&1)||!(x>>20&1)||!(x>>26&1)) return Why=SHIELD_NO_CHIP,"this processor's EPT is too old";
    return 0;
}
/* What kind of memory lies there: EPT must repeat what the processor's own list (MTRR) says */
static u64 MtrrDef,MtrrBase[32],MtrrMask[32],MtrrFix[11]; static u32 MtrrCnt; static BOOLEAN MtrrFixed;
static void mtrr_read(void)
{
    static const u16 f[11]={0x250,0x258,0x259,0x268,0x269,0x26A,0x26B,0x26C,0x26D,0x26E,0x26F}; u32 k; u64 cap=rdmsr(0xFE);
    MtrrDef=rdmsr(0x2FF); MtrrCnt=cap&0xFF; if(MtrrCnt>32)MtrrCnt=32;
    MtrrFixed=(cap>>8&1)&&(MtrrDef>>10&1); for(k=0;k<11;k++)MtrrFix[k]=MtrrFixed?rdmsr(f[k]):0;
    for(k=0;k<MtrrCnt;k++){MtrrBase[k]=rdmsr(0x200+2*k);MtrrMask[k]=rdmsr(0x201+2*k);}
}
static u32 mtrr(u64 p)
{
    u32 k,t=0xFF,n;
    if(!(MtrrDef>>11&1)) return 0;
    if(p<0x100000&&MtrrFixed){
        if(p<0x80000) return (MtrrFix[0]>>(p>>16)*8)&0xFF;
        if(p<0xC0000) return (MtrrFix[1+((p-0x80000)>>17)]>>((p>>14)&7)*8)&0xFF;
        return (MtrrFix[3+((p-0xC0000)>>15)]>>((p>>12)&7)*8)&0xFF;
    }
    for(k=0;k<MtrrCnt;k++) if((MtrrMask[k]>>11&1)&&!((p^MtrrBase[k])&MtrrMask[k]&~0xFFFULL)){
        n=MtrrBase[k]&0xFF; if(!n) return 0;
        t=t==0xFF?n:(t==n?t:(t==4||n==4)?4:0);
    }
    return t==0xFF?(MtrrDef&0xFF):t;
}
static int vmx_prepare(void)
{
    u32 k,j,t; u64 p,*s; int mixed;
    mtrr_read(); Wb=6<<3;
    for(k=0;k<GIGS*512;k++){
        p=(u64)k<<21; if(p>>Width) break;
        t=mtrr(p); mixed=p<0x200000;
        for(j=0;j<MtrrCnt&&!mixed;j++) if((MtrrMask[j]>>11&1)&&((~MtrrMask[j]&0x1FF000)!=0x1FF000)&&!((p^MtrrBase[j])&MtrrMask[j]&~0x1FFFFFULL)) mixed=1;
        if(!mixed){Map2[k]=p|BIG|(t<<3)|7;continue;}
        if(PoolUsed>=POOL/2) return 0;
        s=Pool+512*PoolUsed; Map2[k]=apa(s)|7; PoolUsed++;
        for(j=0;j<512;j++) s[j]=(p|((u64)j<<12))|((u64)mtrr(p|((u64)j<<12))<<3)|7;
    }
    for(k=0x480;k<=0x491;k++){Bits[k/8]|=1<<(k&7);Bits[0x800+k/8]|=1<<(k&7);}
    k=0x3A; Bits[k/8]|=1<<(k&7); Bits[0x800+k/8]|=1<<(k&7);
    return 1;
}
static u32 allowed(u32 want,u32 msr){u64 c=rdmsr(msr);return (want|(u32)c)&(u32)(c>>32);}
static void vmx_seg(u32 n,u16 sel,u64 gdt)     /* n: 0 es, 1 cs, 2 ss, 3 ds, 4 fs, 5 gs, 6 ldtr, 7 tr */
{
    u8*d=(u8*)(gdt+(sel&~7)); u32 lim=0,ar=0; u64 base=0;
    if((sel&~3)&&!(sel&4)){
        asm volatile("lsl %1,%0":"=r"(lim):"r"((u32)sel):"cc"); asm volatile("lar %1,%0":"=r"(ar):"r"((u32)sel):"cc");
        ar=(ar>>8)&0xF0FF; if(n==7) ar|=2;      /* the task in use is always "busy" */
        base=d[2]|(d[3]<<8)|((u64)d[4]<<16)|((u64)d[7]<<24); if(n>=6) base|=(u64)*(u32*)(d+8)<<32;
    } else ar=0x10000;
    if(n==4) base=rdmsr(0xC0000100);
    if(n==5) base=rdmsr(0xC0000101);
    vw(0x800+2*n,sel); vw(0x4800+2*n,lim); vw(0x4814+2*n,ar); vw(0x6806+2*n,base);
    if(n==7){vw(0xC0C,sel&~7);vw(0x6C0A,base);}
}
static int vmx_raise(VCPU*v)
{
    struct{u16 l;u64 b;}__attribute__((packed)) g,i; u16 s; u64 cr0,cr4,old0,old4,x; u8 bad; u32 rev=(u32)rdmsr(0x480)&0x7FFFFFFF; int r;
    u64 pv=v->host_pa,pc=v->ctl_pa;
    asm volatile("mov %%cr0,%0":"=r"(old0)); asm volatile("mov %%cr4,%0":"=r"(old4));
    x=rdmsr(0x3A); if(!(x&1)) wrmsr(0x3A,x|5);
    cr0=(old0|rdmsr(0x486))&rdmsr(0x487); cr4=(old4|rdmsr(0x488)|(1<<13))&rdmsr(0x489);
    if(cr0!=(old0|0x20)) return 3;
    asm volatile("mov %0,%%cr0"::"r"(cr0)); asm volatile("mov %0,%%cr4"::"r"(cr4));
    *(u32*)v->host=rev; *(u32*)v->ctl=rev; r=4;
    asm volatile("vmxon %1\n setna %0":"=qm"(bad):"m"(pv):"cc","memory"); if(bad) goto undo;
    r=5;
    asm volatile("vmclear %1\n setna %0":"=qm"(bad):"m"(pc):"cc","memory"); if(bad) goto off;
    asm volatile("vmptrld %1\n setna %0":"=qm"(bad):"m"(pc):"cc","memory"); if(bad) goto off;

    vw(0x4000,allowed(0,0x48D));                                            /* interrupts go straight to PawOS */
    vw(0x4002,allowed((1u<<28)|(1u<<31),0x48E));
    vw(0x401E,allowed((1<<1)|(1<<3)|(1<<12)|(1<<20)|(1<<26),0x48B));        /* EPT; RDTSCP, INVPCID, XSAVES, TPAUSE go on working */
    vw(0x400C,allowed((1<<2)|(1<<9),0x48F)); vw(0x4012,allowed((1<<2)|(1<<9),0x490));
    vw(0x4004,0); vw(0x400A,0); vw(0x400E,0); vw(0x4010,0); vw(0x4014,0); vw(0x4016,0);
    vw(0x2004,BitsPa); vw(0x201A,Map4Pa|6|(3<<3)); vw(0x2800,~0ULL); vw(0x2802,rdmsr(0x1D9));
    vw(0x202C,0);                                                           /* XSAVES: nothing to watch */

    asm volatile("sgdt %0":"=m"(g)); asm volatile("sidt %0":"=m"(i));
    asm volatile("mov %%es,%0":"=r"(s)); vmx_seg(0,s,g.b);
    asm volatile("mov %%cs,%0":"=r"(s)); vmx_seg(1,s,g.b); vw(0xC02,s);
    asm volatile("mov %%ss,%0":"=r"(s)); vmx_seg(2,s,g.b); vw(0xC04,s&~7);
    asm volatile("mov %%ds,%0":"=r"(s)); vmx_seg(3,s,g.b);
    asm volatile("mov %%fs,%0":"=r"(s)); vmx_seg(4,s,g.b);
    asm volatile("mov %%gs,%0":"=r"(s)); vmx_seg(5,s,g.b);
    asm volatile("sldt %0":"=r"(s)); vmx_seg(6,s,g.b);
    asm volatile("str %0":"=r"(s)); vmx_seg(7,s,g.b);
    vw(0xC00,0);vw(0xC06,0);vw(0xC08,0);vw(0xC0A,0);
    vw(0x4810,g.l);vw(0x6816,g.b);vw(0x4812,i.l);vw(0x6818,i.b);
    vw(0x4824,0);vw(0x4826,0);vw(0x6822,0);
    vw(0x482A,rdmsr(0x174));vw(0x6824,rdmsr(0x175));vw(0x6826,rdmsr(0x176)); vw(0x4C00,0);vw(0x6C10,0);vw(0x6C12,0);
    asm volatile("mov %%cr3,%0":"=r"(x)); vw(0x6802,x); asm volatile("mov %%dr7,%0":"=r"(x)); vw(0x681A,x);
    vw(0x6800,cr0);vw(0x6804,cr4); vw(0x6000,0x20);vw(0x6004,old0); vw(0x6002,1<<13);vw(0x6006,old4);
    vw(0x6C00,cr0);vw(0x6C02,v->cr3);vw(0x6C04,cr4&~((1ULL<<17)|(1ULL<<7))); vw(0x6C06,0);vw(0x6C08,0);
    vw(0x6C0C,Gdt);vw(0x6C0E,Idt);
    *(VCPU**)(v->stack+16384-8)=v; vw(0x6C14,(u64)v->stack+16384-32); vw(0x6C16,(u64)in_copy(ADDR(VmxDoor)));
    vw(V_RIP,v->back);
    flush_ept();
    asm volatile("sgdt %0":"=m"(v->oldg)); asm volatile("sidt %0":"=m"(v->oldi));
#ifdef SHIELD_BREAK
    if(v->cpu+1==SHIELD_BREAK) vw(0x4822,0x89);                             /* test: a processor that refuses */
#endif
    r=VmxLaunch(); if(!r) return 0;                                         /* returns INSIDE */
    if(r==3) goto off;
    say("[SHIELD] vmlaunch error ");hex(vr(0x4400));say("\r\n"); r=100+(int)vr(0x4400);
off: asm volatile("vmxoff":::"cc");
undo: asm volatile("mov %0,%%cr4"::"r"(old4)); asm volatile("mov %0,%%cr0"::"r"(old0));
    return r;
}
