/* Linux rewrites its own instructions at boot to fit the processor. We always use the plain version. */
#ifndef _ASM_X86_ALTERNATIVE_H
#define _ASM_X86_ALTERNATIVE_H
#include <linux/types.h>
#include <linux/stringify.h>
#include <linux/objtool.h>
#include <asm/asm.h>
#define ALT_FLAGS_SHIFT 16
#define ALT_NOT(f) (f)
#define ALT_DIRECT_CALL(f) (f)
#ifndef __ASSEMBLY__
#include <linux/stddef.h>
#define LOCK_PREFIX_HERE ""
#define LOCK_PREFIX "\n\tlock "
#undef ANNOTATE_IGNORE_ALTERNATIVE
#define ANNOTATE_IGNORE_ALTERNATIVE ""
#define ALTERNATIVE(old, new, f) old "\n"
#define ALTERNATIVE_2(old, n1, f1, n2, f2) old "\n"
#define ALTERNATIVE_3(old, n1, f1, n2, f2, n3, f3) old "\n"
#define ALTERNATIVE_TERNARY(old, f, yes, no) no "\n"
#define alternative(old, new, f) asm volatile(old : : : "memory")
#define alternative_2(old, n1, f1, n2, f2) asm volatile(old : : : "memory")
#define alternative_input(old, new, f, input...) asm volatile(old : : "i" (0), ## input) /* the "i" (0) keeps the numbers of the operands as Linux counts them */
#define alternative_io(old, new, f, output, input...) asm volatile(old : output : "i" (0), ## input)
#define ASM_OUTPUT2(a...) a
#define ASM_NO_INPUT_CLOBBER(clbr...) "i" (0) : clbr
#define ALT_OUTPUT_SP(...) ASM_CALL_CONSTRAINT, ## __VA_ARGS__
#endif
#endif
