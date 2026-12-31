/* Plain "try, then wait" locks. The interrupt level is handled where Linux's _raw_spin_lock() lives. */
#ifndef _GRAFT_ASM_SPINLOCK_H
#define _GRAFT_ASM_SPINLOCK_H
#include <asm/spinlock_types.h>
#include <asm/processor.h>
static __always_inline int arch_spin_is_locked(arch_spinlock_t *l) { return l->locked; }
static __always_inline int arch_spin_value_unlocked(arch_spinlock_t l) { return !l.locked; }
static __always_inline int arch_spin_is_contended(arch_spinlock_t *l) { return 0; }
static __always_inline int arch_spin_trylock(arch_spinlock_t *l) { return !__atomic_exchange_n(&l->locked, 1, __ATOMIC_ACQUIRE); }
static __always_inline void arch_spin_lock(arch_spinlock_t *l) { while (!arch_spin_trylock(l)) while (l->locked) cpu_relax(); }
static __always_inline void arch_spin_unlock(arch_spinlock_t *l) { __atomic_store_n(&l->locked, 0, __ATOMIC_RELEASE); }
static __always_inline int arch_read_trylock(arch_rwlock_t *l)
{
	int v = l->cnts;
	return v >= 0 && __atomic_compare_exchange_n(&l->cnts, &v, v + 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}
static __always_inline int arch_write_trylock(arch_rwlock_t *l)
{
	int v = 0;
	return __atomic_compare_exchange_n(&l->cnts, &v, -1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}
static __always_inline void arch_read_lock(arch_rwlock_t *l) { while (!arch_read_trylock(l)) cpu_relax(); }
static __always_inline void arch_write_lock(arch_rwlock_t *l) { while (!arch_write_trylock(l)) cpu_relax(); }
static __always_inline void arch_read_unlock(arch_rwlock_t *l) { __atomic_sub_fetch(&l->cnts, 1, __ATOMIC_RELEASE); }
static __always_inline void arch_write_unlock(arch_rwlock_t *l) { __atomic_store_n(&l->cnts, 0, __ATOMIC_RELEASE); }
#define arch_rwlock_is_contended(l) 0
#endif
