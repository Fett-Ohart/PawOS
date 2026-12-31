/* Linux counts time in a variable that its clock interrupt moves on. Ours is asked for when needed. */
#include_next <linux/jiffies.h>
#ifndef _GRAFT_JIFFIES
#define _GRAFT_JIFFIES
unsigned long graft_jiffies(void);
/* In these files jiffies is only the name of a function's own number. A macro would call that number as a function. */
#ifndef GRAFT_FILE_phy
#define jiffies graft_jiffies()
#define get_jiffies_64() ((u64)graft_jiffies())
#endif
#endif
