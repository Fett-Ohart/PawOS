/* Linux's own, and for a card's first start a note in the log before its registers are touched (kernel/mm.c, graft_step) */
#include_next <asm/io.h>
#if (defined(GRAFT_FILE_amdgpu_reg_access) || defined(GRAFT_FILE_amdgpu_doorbell_mgr)) && !defined(_GRAFT_STEPS)
#define _GRAFT_STEPS
#include <linux/atomic.h>
#include <linux/instruction_pointer.h>
extern bool graft_steps;
void graft_step(char kind, const volatile void *p, u64 v, unsigned long from);
#define GRAFT_STEP(kind, p, v) (unlikely(graft_steps) ? graft_step(kind, (const volatile void __force *)(p), v, _RET_IP_) : (void)0)
#undef readl
#undef writel
#define readl(p) (GRAFT_STEP('R', p, 0), readl(p))
#define writel(v, p) (GRAFT_STEP('W', p, v), writel(v, p))
#define atomic64_set(p, v) (GRAFT_STEP('B', p, v), atomic64_set(p, v)) /* a queue's bell */
#endif
