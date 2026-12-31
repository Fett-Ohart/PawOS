#ifndef _GRAFT_ASM_SMP_H
#define _GRAFT_ASM_SMP_H
#include <linux/cpumask.h>
#include <asm/cpumask.h>
#include <asm/current.h>
#include <asm/thread_info.h>
DECLARE_PER_CPU_READ_MOSTLY(cpumask_var_t, cpu_sibling_map);
DECLARE_PER_CPU_READ_MOSTLY(cpumask_var_t, cpu_core_map);
DECLARE_PER_CPU_READ_MOSTLY(cpumask_var_t, cpu_die_map);
DECLARE_PER_CPU_READ_MOSTLY(u32, x86_cpu_to_apicid);
#define raw_smp_processor_id() graft_cpu()
#define __smp_processor_id() graft_cpu()
#define safe_smp_processor_id() graft_cpu()
static inline void arch_smp_send_reschedule(int cpu) { }
void arch_send_call_function_single_ipi(int cpu);
void arch_send_call_function_ipi_mask(const struct cpumask *mask);
int wbinvd_on_all_cpus(void);
void wbinvd_on_cpu(int cpu);
#endif
