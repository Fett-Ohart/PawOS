/* PawOS Shield: the few lines that C can't do. GPL-2.0-or-later */
.text
.globl AskAmd, AskIntel
AskAmd:     vmmcall
            ret
AskIntel:   vmcall
            ret

/* The stack on the way in, the same for both makers */
.macro SAVE
    push %r15; push %r14; push %r13; push %r12; push %r11; push %r10; push %r9; push %r8
    push %rdi; push %rsi; push %rbp; push %rbx; push %rdx; push %rcx
    mov %rsp, %rcx              /* REGS */
    mov 15*8+24(%rsp), %rdx     /* VCPU */
    cld
    sub $40, %rsp
.endm
.macro RESTORE
    add $40, %rsp
    pop %rcx; pop %rdx; pop %rbx; pop %rbp; pop %rsi; pop %rdi
    pop %r8; pop %r9; pop %r10; pop %r11; pop %r12; pop %r13; pop %r14; pop %r15
.endm
.macro LEAVE_PAWOS
    pushfq
    cli
    push %rbx; push %rbp; push %rsi; push %rdi; push %r12; push %r13; push %r14; push %r15
.endm
.macro BACK_IN_PAWOS
    pop %r15; pop %r14; pop %r13; pop %r12; pop %rdi; pop %rsi; pop %rbp; pop %rbx
    popfq
    ret
.endm

/* PawOS goes on here, now inside. Returns 0 to whoever called SvmLaunch or VmxLaunch */
.globl ShieldInside
ShieldInside:
    xor %eax, %eax
    BACK_IN_PAWOS

/* AMD. rcx = vmcb, rdx = its physical address, r8 = top of the Shield's stack, r9 = VCPU */
.globl SvmLaunch
SvmLaunch:
    LEAVE_PAWOS
    mov %rsp, 0x5D8(%rcx)
    mov 40(%r9), %rax
    mov %rax, 0x578(%rcx)
    pushfq; pop %rax
    mov %rax, 0x570(%rcx)
    mov %r8, %rsp
    sub $32, %rsp
    mov %rdx, 16(%rsp)
    mov %r9, 24(%rsp)
    lgdt 8(%r9)                 /* from here on the Shield stands on its own feet: */
    lidt 24(%r9)
    mov (%r9), %rax             /* own tables, own memory */
    mov %rax, %cr3
    mov %rdx, %rax
1:  vmrun %rax                  /* PawOS runs in here, until something needs the Shield */
    push %rax
    SAVE
    call SvmExit
    RESTORE
    pop %rax
    mov 16(%rsp), %rax
    jmp 1b

/* Intel. Returns 1 or 2 if the processor refused */
.globl VmxLaunch
VmxLaunch:
    LEAVE_PAWOS
    mov $0x681C, %eax           /* PawOS's stack */
    vmwrite %rsp, %rax
    pushfq; pop %rcx
    mov $0x6820, %eax           /* and flags */
    vmwrite %rcx, %rax
    vmlaunch
    mov $1, %eax
    mov $2, %ecx
    cmovc %ecx, %eax
    BACK_IN_PAWOS

.globl VmxDoor                  /* the processor comes here whenever PawOS needs the Shield */
VmxDoor:
    push %rax
    SAVE
    call VmxExit
    RESTORE
    pop %rax
    vmresume
    sub $40, %rsp
    call VmxStuck

/* rcx = VCPU. The processor refused PawOS's state: back to where VmxLaunch was called from, with 3 */
.globl VmxBackOut
VmxBackOut:
    mov $0x681C, %eax
    vmread %rax, %rsi
    mov $0x6802, %eax
    vmread %rax, %rdi
    lgdt 48(%rcx)
    lidt 64(%rcx)
    mov %rdi, %cr3
    mov %rsi, %rsp
    mov $3, %eax
    BACK_IN_PAWOS

/* A fault inside the Shield itself */
.globl ShieldTrouble
ShieldTrouble:
    mov %rsp, %rcx
    and $-16, %rsp
    sub $32, %rsp
    call ShieldBroken

/* A non-maskable interrupt that arrived while the Shield was working: remembered, PawOS gets it */
.globl ShieldNmi
ShieldNmi:
    lock incl NmiSeen(%rip)
    iretq
