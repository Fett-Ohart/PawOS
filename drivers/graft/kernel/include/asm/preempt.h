/* NT has no preemption counter to share. Its interrupt level (IRQL) answers the same questions. */
#ifndef _GRAFT_ASM_PREEMPT_H
#define _GRAFT_ASM_PREEMPT_H
#include <asm/current.h>
#define PREEMPT_ENABLED 0
int graft_preempt_count(void);
void graft_preempt_add(int v);
#define preempt_count() graft_preempt_count()
#define preempt_count_set(pc) do { } while (0)
#define init_task_preempt_count(p) do { } while (0)
#define init_idle_preempt_count(p, cpu) do { } while (0)
static __always_inline void set_preempt_need_resched(void) { }
static __always_inline void clear_preempt_need_resched(void) { }
static __always_inline bool test_preempt_need_resched(void) { return false; }
static __always_inline void __preempt_count_add(int v) { graft_preempt_add(v); }
static __always_inline void __preempt_count_sub(int v) { graft_preempt_add(-v); }
static __always_inline int __preempt_count_add_return(int v) { graft_preempt_add(v); return graft_preempt_count(); }
static __always_inline int __preempt_count_sub_return(int v) { graft_preempt_add(-v); return graft_preempt_count(); }
static __always_inline bool __preempt_count_dec_and_test(void) { graft_preempt_add(-1); return false; }
static __always_inline bool should_resched(int o) { return false; }
#endif
