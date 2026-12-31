/*
 * PROJECT:     ReactOS Runtime Library (RTL)
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Exception support for AMD64
 * COPYRIGHT:   Copyright 2010-2026 Timo Kreuzer <timo.kreuzer@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <asm.inc>
#include <ksamd64.inc>

/* FUNCTIONS *****************************************************************/

.code64

/*
 * VOID
 * RtlCaptureContext(
 *     _Out_ PCONTEXT ContextRecord@<rcx>);
 */
PUBLIC RtlCaptureContext
.PROC RtlCaptureContext

    /* Push rflags */
    pushfq
    .ALLOCSTACK 8
    .ENDPROLOG

    /* Save rax first, we use it later to copy some data */
    mov [rcx + CxRax], rax

    /* Set ContextFlags */
    mov dword ptr [rcx + CxContextFlags], (CONTEXT_FULL or CONTEXT_SEGMENTS)

    /* Store the basic register context */
    mov [rcx + CxRcx], rcx
    mov [rcx + CxRdx], rdx
    mov [rcx + CxRbx], rbx
    mov [rcx + CxRsi], rsi

    /* Load return address in rax */
    mov rax, [rsp + 8]

    mov [rcx + CxRdi], rdi
    mov [rcx + CxRbp], rbp
    mov [rcx + CxR8], r8
    mov [rcx + CxR9], r9
    mov [rcx + CxR10], r10

    /* Store the return address */
    mov [rcx + CxRip], rax

    mov [rcx + CxR11], r11
    mov [rcx + CxR12], r12
    mov [rcx + CxR13], r13
    mov [rcx + CxR14], r14
    mov [rcx + CxR15], r15

    /* Load former stack pointer in rax */
    lea rax, [rsp + 16]

    /* Store segment selectors */
    mov [rcx + CxSegCs], cs
    mov [rcx + CxSegDs], ds
    mov [rcx + CxSegEs], es
    mov [rcx + CxSegFs], fs
    mov [rcx + CxSegGs], gs
    mov [rcx + CxSegSs], ss

    /* Store stack pointer */
    mov [rcx + CxRsp], rax

    /* Load eflags into eax */
    mov eax, [rsp]

    /* Store mxcsr */
    stmxcsr [rcx + CxMxCsr]

    /* Store eflags */
    mov [rcx + CxEFlags], eax

    /* Check if we are in kernel mode */
    test byte ptr [rcx + CxSegCs], MODE_MASK
    jnz RtlCaptureContextUM

    /* Store xmm registers */
    movups [rcx + CxXmm0], xmm0
    movups [rcx + CxXmm1], xmm1
    movups [rcx + CxXmm2], xmm2
    movups [rcx + CxXmm3], xmm3
    movups [rcx + CxXmm4], xmm4
    movups [rcx + CxXmm5], xmm5
    movups [rcx + CxXmm6], xmm6
    movups [rcx + CxXmm7], xmm7
    movups [rcx + CxXmm8], xmm8
    movups [rcx + CxXmm9], xmm9
    movups [rcx + CxXmm10], xmm10
    movups [rcx + CxXmm11], xmm11
    movups [rcx + CxXmm12], xmm12
    movups [rcx + CxXmm13], xmm13
    movups [rcx + CxXmm14], xmm14
    movups [rcx + CxXmm15], xmm15

#if (NTDDI_VERSION >= NTDDI_WIN8)
    /*
     * Windows 8+ initializes the minimal floating-point save header even for
     * kernel callers, without saving the legacy floating-point registers.
     */
    mov word ptr [rcx + CxFltSave + LfControlWord], HEX(27f)
    mov word ptr [rcx + CxFltSave + LfStatusWord], 0
    mov byte ptr [rcx + CxFltSave + LfTagWord], 0
    mov byte ptr [rcx + CxFltSave + LfTagWord + 1], 0
    stmxcsr [rcx + CxFltSave + LfMxCsr]
#endif

    jmp RtlCaptureContextExit

RtlCaptureContextUM:

    /* Store MXCSR, legacy floating point, MMX and XMM registers */
    fxsave [rcx + CxFltSave]

    /*
     * Match Windows' normalized XSAVE header values. Some CPUs/VMs expose a
     * narrower MXCSR mask through FXSAVE, and FXSAVE can preserve stale x87
     * exception instruction/data pointers.
     */
    mov dword ptr [rcx + CxFltSave + LfMxCsr_Mask], HEX(2ffff)
    mov word ptr [rcx + CxFltSave + LfErrorOpcode], 0
    mov dword ptr [rcx + CxFltSave + LfErrorOffset], 0
    mov word ptr [rcx + CxFltSave + LfErrorSelector], 0
    mov dword ptr [rcx + CxFltSave + LfDataOffset], 0
    mov word ptr [rcx + CxFltSave + LfDataSelector], 0

RtlCaptureContextExit:

    /* Cleanup stack and return */
    add rsp, 8
    ret
.ENDP

/*
 * VOID
 * RtlpRestoreContextInternal(
 *     _In_ PCONTEXT ContextRecord@<rcx>);
 */
PUBLIC RtlpRestoreContextInternal
.PROC RtlpRestoreContextInternal

    /* Allocate space */
    sub rsp, HEX(8)
    .ALLOCSTACK 8
    .ENDPROLOG

    /* Load the target stack pointer into rdx */
    mov rdx, [rcx + CxRsp]

    /* Load EFlags into rax (zero extended) */
    mov eax, [rcx + CxEFlags]

    /* Load the return address into r8 */
    mov r8, [rcx + CxRip]

    /* Load rdx restore value into r9 */
    mov r9, [rcx + CxRdx]

    /* Copy Return address (now in r8) to the target stack */
    mov [rdx - 2 * 8], r8

    /* Copy Eflags (now in rax) to the target stack */
    mov [rdx - 3 * 8], rax

    /* Copy the value for rdx (now in r9) to the target stack */
    mov [rdx - 4 * 8], r9

    /* Restore the integer registers */
    mov rbx, [rcx + CxRbx]
    mov rsi, [rcx + CxRsi]
    mov rdi, [rcx + CxRdi]
    mov rbp, [rcx + CxRbp]
    mov r10, [rcx + CxR10]
    mov r11, [rcx + CxR11]
    mov r12, [rcx + CxR12]
    mov r13, [rcx + CxR13]
    mov r14, [rcx + CxR14]
    mov r15, [rcx + CxR15]

    /* Restore segment selectors */
    mov ds, [rcx + CxSegDs] // FIXME: WOW64 context?
    mov es, [rcx + CxSegEs]
    mov fs, [rcx + CxSegFs]
    //mov gs, [rcx + CxSegGs]
    //mov ss, [rcx + CxSegSs]

    /* Restore the registers we used */
    mov r8,  [rcx + CxR8]
    mov r9,  [rcx + CxR9]

    /* Check if we go to user mode */
    test byte ptr [rcx + CxSegCs], MODE_MASK
    jnz RtlRestoreContextUM

    /* Restore MXCSR */
    ldmxcsr [rcx + CxMxCsr]

    /* Restore xmm registers */
    movups xmm0, [rcx + CxXmm0]
    movups xmm1, [rcx + CxXmm1]
    movups xmm2, [rcx + CxXmm2]
    movups xmm3, [rcx + CxXmm3]
    movups xmm4, [rcx + CxXmm4]
    movups xmm5, [rcx + CxXmm5]
    movups xmm6, [rcx + CxXmm6]
    movups xmm7, [rcx + CxXmm7]
    movups xmm8, [rcx + CxXmm8]
    movups xmm9, [rcx + CxXmm9]
    movups xmm10, [rcx + CxXmm10]
    movups xmm11, [rcx + CxXmm11]
    movups xmm12, [rcx + CxXmm12]
    movups xmm13, [rcx + CxXmm13]
    movups xmm14, [rcx + CxXmm14]
    movups xmm15, [rcx + CxXmm15]

    jmp RtlRestoreContextExit

RtlRestoreContextUM:

    /* Restore MXCSR, legacy floating point, MMX and XMM registers */
    fxrstor [rcx + CxFltSave]

RtlRestoreContextExit:

    /* Check if we go to a different cs */
    mov ax, cs
    cmp [rcx + CxSegCs], ax
    jne ReturnFar

    /* Restore rax and rcx */
    mov rax, [rcx + CxRax]
    mov rcx, [rcx + CxRcx]

    /* Switch to the target stack */
    lea rsp, [rdx - 4 * 8]

    /* Pop rdx from the stack */
    pop rdx

    /* Pop Eflags from the stack */
    popfq

    /* Return and fix up the stack */
    ret 8

ReturnFar:

    // We should never need this path
    int HEX(2c)

    /* Put cs on the stack for the far return */
    mov ax, [rcx + CxSegCs]
    mov [rdx - 1 * 8], ax

    /* Load ss */
    mov ss, [rcx + CxSegSs]

    /* Restore rax and rcx */
    mov rax, [rcx + CxRax]
    mov rcx, [rcx + CxRcx]

    /* Switch to the target stack */
    lea rsp, [rdx - 4 * 8]

    /* Pop rdx from the stack */
    pop rdx

    /* Pop Eflags from the stack */
    popfq

    /* Return far */
    retf

.ENDP

/*
 * The stack while a frame consolidation callback (a C++ catch block) runs:
 * home space, a copy of the context to restore, a machine frame.
 */
#define CONS_CONTEXT    HEX(20)
#define CONS_MACHFRAME  (CONS_CONTEXT + CONTEXT_FRAME_LENGTH)
#define CONS_LENGTH     (CONS_MACHFRAME + 5 * 8)

/*
 * Never called directly, RtlpConsolidateFrames has made the stack ready.
 *
 * The unwind data makes this function look like it was called by the function
 * that has the catch block. When the catch block throws again, the unwinder
 * must not see the frames in between: they are unwound already, and a second
 * time would destroy their objects twice.
 */
.PROC RcConsolidateFrames

    .pushframe
    .allocstack CONS_MACHFRAME
    .savereg rbx, CONS_CONTEXT + CxRbx
    .savereg rbp, CONS_CONTEXT + CxRbp
    .savereg rsi, CONS_CONTEXT + CxRsi
    .savereg rdi, CONS_CONTEXT + CxRdi
    .savereg r12, CONS_CONTEXT + CxR12
    .savereg r13, CONS_CONTEXT + CxR13
    .savereg r14, CONS_CONTEXT + CxR14
    .savereg r15, CONS_CONTEXT + CxR15
    .savexmm128 xmm6, CONS_CONTEXT + CxXmm6
    .savexmm128 xmm7, CONS_CONTEXT + CxXmm7
    .savexmm128 xmm8, CONS_CONTEXT + CxXmm8
    .savexmm128 xmm9, CONS_CONTEXT + CxXmm9
    .savexmm128 xmm10, CONS_CONTEXT + CxXmm10
    .savexmm128 xmm11, CONS_CONTEXT + CxXmm11
    .savexmm128 xmm12, CONS_CONTEXT + CxXmm12
    .savexmm128 xmm13, CONS_CONTEXT + CxXmm13
    .savexmm128 xmm14, CONS_CONTEXT + CxXmm14
    .savexmm128 xmm15, CONS_CONTEXT + CxXmm15
    .ENDPROLOG

    /* Call the callback with the exception record (already in rcx) */
    call r8

    /* It returned the address to continue at */
    mov [rsp + CONS_CONTEXT + CxRip], rax
    lea rcx, [rsp + CONS_CONTEXT]
    call RtlpRestoreContextInternal

    int HEX(2c)
.ENDP

/*
 * DECLSPEC_NORETURN
 * VOID
 * RtlpConsolidateFrames(
 *     _In_ PCONTEXT ContextRecord@<rcx>,
 *     _In_ PEXCEPTION_RECORD ExceptionRecord@<rdx>,
 *     _In_ PVOID (*Callback)(PEXCEPTION_RECORD)@<r8>);
 */
PUBLIC RtlpConsolidateFrames
.PROC RtlpConsolidateFrames
    .ENDPROLOG

    /* Allocate the frame, this function does not return */
    sub rsp, CONS_LENGTH
    and rsp, -16

    /* Copy the context */
    mov rsi, rcx
    lea rdi, [rsp + CONS_CONTEXT]
    mov ecx, CONTEXT_FRAME_LENGTH / 8
    cld
    rep movsq

    /* Build the machine frame, only rip and rsp are used */
    xor eax, eax
    mov [rsp + CONS_MACHFRAME + 1 * 8], rax
    mov [rsp + CONS_MACHFRAME + 2 * 8], rax
    mov [rsp + CONS_MACHFRAME + 4 * 8], rax
    mov rax, [rsp + CONS_CONTEXT + CxRip]
    mov [rsp + CONS_MACHFRAME + 0 * 8], rax
    mov rax, [rsp + CONS_CONTEXT + CxRsp]
    mov [rsp + CONS_MACHFRAME + 3 * 8], rax

    mov rcx, rdx
    jmp RcConsolidateFrames
.ENDP

EXTERN RtlpCheckForActiveDebugger:PROC
EXTERN RtlDispatchException:PROC
EXTERN ZwContinue:PROC
EXTERN ZwRaiseException:PROC
EXTERN RtlRaiseStatus:PROC

/*
 * VOID
 * RtlRaiseException (
 *     _In_ PEXCEPTION_RECORD ExceptionRecord);
 */
PUBLIC RtlRaiseException
.PROC RtlRaiseException

    /* Allocate stack space for a CONTEXT record */
    sub rsp, CONTEXT_FRAME_LENGTH + 8
    .allocstack CONTEXT_FRAME_LENGTH + 8

    /* Save the ExceptionRecord pointer */
    mov [rsp + CONTEXT_FRAME_LENGTH + 8 + P1Home], rcx

    .endprolog

    /* Save the return address in EXCEPTION_RECORD.ExceptionAddress */
    mov rdx, [rsp + CONTEXT_FRAME_LENGTH + 8]
    mov [rcx + ErExceptionAddress], rdx

    /* Capture the current context */
    mov rcx, rsp
    call RtlCaptureContext

    /* Fix up CONTEXT.Rip for the caller (RtlCaptureContext doesn't change rdx!) */
    mov [rsp + CxRip], rdx

    /* Fix up CONTEXT.Rsp for the caller (+8 for the return address) */
    lea rdx, [rsp + CONTEXT_FRAME_LENGTH + 8 + 8]
    mov [rsp + CxRsp], rdx

    /* Check if a user mode debugger is active */
    call RtlpCheckForActiveDebugger
    test al, al
    mov r8b, 1
    jnz RaiseException

    /* Dispatch the exception */
    mov rcx, [rsp + CONTEXT_FRAME_LENGTH + 8 + P1Home]
    mov rdx, rsp
    call RtlDispatchException

    /* Check if it was handled */
    test al, al
    mov r8b, 0
    jz RaiseException

    /* It was handled, continue with the updated context */
    mov rcx, rsp
    mov dl, 0
    call  ZwContinue
    jmp RaiseStatus

RaiseException:

    mov rcx, [rsp + CONTEXT_FRAME_LENGTH + 8 + P1Home]
    mov rdx, rsp
    call ZwRaiseException

RaiseStatus:

    mov rcx, rax
    mov rdx, rsp
    call RtlRaiseStatus

    int HEX(2c)
.ENDP


END
