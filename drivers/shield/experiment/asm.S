.text
.globl ShieldCall
ShieldCall:            /* rcx=op rdx=a r8=b, answer in rax */
    vmmcall
    ret
.globl ShieldLaunch
ShieldLaunch:          /* rcx=vmcb va, rdx=vmcb pa, r8=host stack top, r9=vcpu */
    pushfq
    cli
    push %rbx; push %rbp; push %rsi; push %rdi; push %r12; push %r13; push %r14; push %r15
    mov %rsp, 0x5D8(%rcx)
    mov 40(%r9), %rax          /* where PawOS goes on: the visible copy of "inside" */
    mov %rax, 0x578(%rcx)
    pushfq; pop %rax
    mov %rax, 0x570(%rcx)
    mov %r8, %rsp
    sub $32, %rsp
    mov %rdx, 16(%rsp)     /* vmcb pa */
    mov %r9, 24(%rsp)      /* vcpu */
    lgdt 8(%r9)                /* from here on the shield stands on its own feet: */
    lidt 24(%r9)
    mov (%r9), %rax            /* own tables, own memory */
    mov %rax, %cr3
    mov %rdx, %rax
1:  vmrun %rax             /* PawOS runs here, until something needs the shield */
    push %r15; push %r14; push %r13; push %r12; push %r11; push %r10; push %r9; push %r8
    push %rdi; push %rsi; push %rbp; push %rbx; push %rdx; push %rcx
    mov %rsp, %rcx             /* regs */
    mov 14*8+24(%rsp), %rdx    /* vcpu */
    cld
    sub $32, %rsp
    call ShieldExit
    add $32, %rsp
    pop %rcx; pop %rdx; pop %rbx; pop %rbp; pop %rsi; pop %rdi
    pop %r8; pop %r9; pop %r10; pop %r11; pop %r12; pop %r13; pop %r14; pop %r15
    mov 16(%rsp), %rax
    jmp 1b
.globl ShieldInside
ShieldInside:
    pop %r15; pop %r14; pop %r13; pop %r12; pop %rdi; pop %rsi; pop %rbp; pop %rbx
    popfq
    ret
.globl ShieldTrouble
ShieldTrouble:         /* a fault inside the shield itself */
    mov %rsp, %rcx
    and $-16, %rsp
    sub $32, %rsp
    call ShieldBroken
