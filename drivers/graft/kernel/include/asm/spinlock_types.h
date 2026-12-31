#ifndef _GRAFT_ASM_SPINLOCK_TYPES_H
#define _GRAFT_ASM_SPINLOCK_TYPES_H
#include <linux/types.h>
typedef struct { volatile int locked; } arch_spinlock_t;
#define __ARCH_SPIN_LOCK_UNLOCKED { 0 }
typedef struct { volatile int cnts; } arch_rwlock_t; /* -1: one writer, n: n readers */
#define __ARCH_RW_LOCK_UNLOCKED { 0 }
#endif
