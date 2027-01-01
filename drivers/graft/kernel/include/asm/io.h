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
/* Nouveau reaches its card with these from nearly every file */
#if defined(CONFIG_DRM_NOUVEAU) && !defined(GRAFT_FILE_iomap) && !defined(_GRAFT_STEPS)
#define _GRAFT_STEPS
#include <linux/instruction_pointer.h>
extern bool graft_steps;
void graft_step(char kind, const volatile void *p, u64 v, unsigned long from);
#define GRAFT_STEP(kind, p, v) (unlikely(graft_steps) ? graft_step(kind, (const volatile void __force *)(p), v, _THIS_IP_) : (void)0)
#define ioread32(p) ({ const void __iomem *_sp = (p); GRAFT_STEP('R', _sp, 0); ioread32(_sp); })
#define iowrite32(v, p) ({ u32 _sv = (v); void __iomem *_sp = (p); GRAFT_STEP('W', _sp, _sv); iowrite32(_sv, _sp); })
#endif
