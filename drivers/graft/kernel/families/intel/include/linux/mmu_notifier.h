/* Only xe asks this, in a check for its own programmers that is switched off. Without MMU_NOTIFIER Linux has no answer at all. */
#include_next <linux/mmu_notifier.h>
#if !defined(_GRAFT_MMU_NOTIFIER) && !defined(CONFIG_MMU_NOTIFIER)
#define _GRAFT_MMU_NOTIFIER
struct mmu_interval_notifier;
static inline bool mmu_interval_check_retry(struct mmu_interval_notifier *n, unsigned long seq) { return true; }
#endif
