/* Linux's header has a field called jiffies, so our word of that name (a question to NT's clock) must go. From here on it is
 * the real variable, which kernel/sched.c moves on whenever Linux code gets to run. */
#include <linux/jiffies.h>
#undef jiffies
#include_next <net/mac80211.h>
