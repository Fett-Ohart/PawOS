/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS system libraries
 * FILE:        dll/win32/kernel32/client/amd64/fiber.S
 * PURPOSE:     Fiber context switch code for the amd64 architecture
 */

#include <asm.inc>

EXTERN BaseThreadStartup:PROC

/* The TEB and FIBER. fiber.c checks these numbers while it is compiled. */
#define TEB_StackBase                     HEX(08)
#define TEB_StackLimit                    HEX(10)
#define TEB_FiberData                     HEX(20)
#define TEB_Self                          HEX(30)
#define TEB_ActivationContextStackPointer HEX(2C8)
#define TEB_DeallocationStack             HEX(1478)
#define TEB_GuaranteedStackBytes          HEX(1748)
#define TEB_FlsData                       HEX(17C8)

#define FIBER_StackBase                   HEX(10)
#define FIBER_StackLimit                  HEX(18)
#define FIBER_DeallocationStack           HEX(20)
#define FIBER_Context                     HEX(30)
#define FIBER_GuaranteedStackBytes        HEX(518)
#define FIBER_FlsData                     HEX(510)
#define FIBER_ActivationContextStack      HEX(508)

#define CTX_MxCsr                         (FIBER_Context + HEX(34))
#define CTX_Rcx                           (FIBER_Context + HEX(80))
#define CTX_Rdx                           (FIBER_Context + HEX(88))
#define CTX_Rbx                           (FIBER_Context + HEX(90))
#define CTX_Rsp                           (FIBER_Context + HEX(98))
#define CTX_Rbp                           (FIBER_Context + HEX(0A0))
#define CTX_Rsi                           (FIBER_Context + HEX(0A8))
#define CTX_Rdi                           (FIBER_Context + HEX(0B0))
#define CTX_R12                           (FIBER_Context + HEX(0D8))
#define CTX_R13                           (FIBER_Context + HEX(0E0))
#define CTX_R14                           (FIBER_Context + HEX(0E8))
#define CTX_R15                           (FIBER_Context + HEX(0F0))
#define CTX_Rip                           (FIBER_Context + HEX(0F8))
#define CTX_ControlWord                   (FIBER_Context + HEX(100))
#define CTX_Xmm6                          (FIBER_Context + HEX(200))

.code64

/* The first switch to a fiber lands here, with an empty return address on its stack */
PUBLIC BaseFiberStartup
FUNC BaseFiberStartup
    sub rsp, 40
    .ALLOCSTACK 40
    .ENDPROLOG

    /* BaseThreadStartup(start address, parameter) ends the thread when the fiber returns */
    mov rax, gs:[TEB_FiberData]
    mov rcx, [rax + CTX_Rcx]
    mov rdx, [rax + CTX_Rdx]
    call BaseThreadStartup
    int 3
ENDFUNC


/* VOID SwitchToFiber(LPVOID Fiber) */
PUBLIC SwitchToFiber
FUNC SwitchToFiber
    .ENDPROLOG

    mov rdx, gs:[TEB_Self]
    mov rax, [rdx + TEB_FiberData]

    /* Save what a function call must not change. The fiber goes on at our return address. */
    mov [rax + CTX_Rbx], rbx
    mov [rax + CTX_Rbp], rbp
    mov [rax + CTX_Rsi], rsi
    mov [rax + CTX_Rdi], rdi
    mov [rax + CTX_R12], r12
    mov [rax + CTX_R13], r13
    mov [rax + CTX_R14], r14
    mov [rax + CTX_R15], r15
    mov r8, [rsp]
    mov [rax + CTX_Rip], r8
    lea r8, [rsp + 8]
    mov [rax + CTX_Rsp], r8
    stmxcsr [rax + CTX_MxCsr]
    fnstcw [rax + CTX_ControlWord]
    movups [rax + CTX_Xmm6 + HEX(00)], xmm6
    movups [rax + CTX_Xmm6 + HEX(10)], xmm7
    movups [rax + CTX_Xmm6 + HEX(20)], xmm8
    movups [rax + CTX_Xmm6 + HEX(30)], xmm9
    movups [rax + CTX_Xmm6 + HEX(40)], xmm10
    movups [rax + CTX_Xmm6 + HEX(50)], xmm11
    movups [rax + CTX_Xmm6 + HEX(60)], xmm12
    movups [rax + CTX_Xmm6 + HEX(70)], xmm13
    movups [rax + CTX_Xmm6 + HEX(80)], xmm14
    movups [rax + CTX_Xmm6 + HEX(90)], xmm15

    /* Save what belongs to the fiber in the TEB */
    mov r8, [rdx + TEB_FlsData]
    mov [rax + FIBER_FlsData], r8
    mov r8, [rdx + TEB_ActivationContextStackPointer]
    mov [rax + FIBER_ActivationContextStack], r8
    mov r8, [rdx + TEB_StackLimit]
    mov [rax + FIBER_StackLimit], r8
    mov r8d, [rdx + TEB_GuaranteedStackBytes]
    mov [rax + FIBER_GuaranteedStackBytes], r8d

    /* Put the new fiber's in */
    mov [rdx + TEB_FiberData], rcx
    mov r8, [rcx + FIBER_FlsData]
    mov [rdx + TEB_FlsData], r8
    mov r8, [rcx + FIBER_ActivationContextStack]
    mov [rdx + TEB_ActivationContextStackPointer], r8
    mov r8, [rcx + FIBER_StackBase]
    mov [rdx + TEB_StackBase], r8
    mov r8, [rcx + FIBER_StackLimit]
    mov [rdx + TEB_StackLimit], r8
    mov r8, [rcx + FIBER_DeallocationStack]
    mov [rdx + TEB_DeallocationStack], r8
    mov r8d, [rcx + FIBER_GuaranteedStackBytes]
    mov [rdx + TEB_GuaranteedStackBytes], r8d

    /* And its registers */
    mov rbx, [rcx + CTX_Rbx]
    mov rbp, [rcx + CTX_Rbp]
    mov rsi, [rcx + CTX_Rsi]
    mov rdi, [rcx + CTX_Rdi]
    mov r12, [rcx + CTX_R12]
    mov r13, [rcx + CTX_R13]
    mov r14, [rcx + CTX_R14]
    mov r15, [rcx + CTX_R15]
    ldmxcsr [rcx + CTX_MxCsr]
    fldcw [rcx + CTX_ControlWord]
    movups xmm6, [rcx + CTX_Xmm6 + HEX(00)]
    movups xmm7, [rcx + CTX_Xmm6 + HEX(10)]
    movups xmm8, [rcx + CTX_Xmm6 + HEX(20)]
    movups xmm9, [rcx + CTX_Xmm6 + HEX(30)]
    movups xmm10, [rcx + CTX_Xmm6 + HEX(40)]
    movups xmm11, [rcx + CTX_Xmm6 + HEX(50)]
    movups xmm12, [rcx + CTX_Xmm6 + HEX(60)]
    movups xmm13, [rcx + CTX_Xmm6 + HEX(70)]
    movups xmm14, [rcx + CTX_Xmm6 + HEX(80)]
    movups xmm15, [rcx + CTX_Xmm6 + HEX(90)]
    mov rsp, [rcx + CTX_Rsp]
    jmp qword ptr [rcx + CTX_Rip]
ENDFUNC

END
