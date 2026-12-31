/* The NT thread that runs right now, dressed up as a Linux task */
#ifndef _GRAFT_ASM_CURRENT_H
#define _GRAFT_ASM_CURRENT_H
#include <linux/compiler.h>
#include <linux/types.h>
#include <asm/percpu.h>
struct task_struct;
struct task_struct *graft_current(void) __attribute_const__;
/* Mentioned in Linux's headers, never used here (the linker would complain) */
struct pcpu_hot { struct task_struct *current_task; unsigned long top_of_stack; int cpu_number; u16 softirq_pending; void *hardirq_stack_ptr; bool hardirq_stack_inuse; };
DECLARE_PER_CPU(struct pcpu_hot, pcpu_hot);
DECLARE_PER_CPU(const struct pcpu_hot, const_pcpu_hot);
#define get_current() graft_current()
#define current graft_current()
#endif
