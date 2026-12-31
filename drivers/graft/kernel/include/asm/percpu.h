/* Per-CPU data: a plain array of copies. The GS register belongs to NT, so no short cuts. */
#ifndef _GRAFT_ASM_PERCPU_H
#define _GRAFT_ASM_PERCPU_H
int graft_cpu(void);
#define __my_cpu_offset per_cpu_offset(graft_cpu())
#include <asm-generic/percpu.h>
#define DECLARE_EARLY_PER_CPU(t, n) DECLARE_PER_CPU(t, n)
#define DECLARE_EARLY_PER_CPU_READ_MOSTLY(t, n) DECLARE_PER_CPU_READ_MOSTLY(t, n)
#define DECLARE_INIT_PER_CPU(v) extern typeof(v) init_per_cpu__##v
#define __percpu_seg_override
#define this_cpu_read_const(v) (*raw_cpu_ptr(&(v)))
#define this_cpu_read_stable(v) (*raw_cpu_ptr(&(v)))
#endif
