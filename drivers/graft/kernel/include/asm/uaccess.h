/* Copies to and from "user space". Our own kernel code gets plain copies, a program's thread careful ones (kernel/sched.c). */
#ifndef _GRAFT_ASM_UACCESS_H
#define _GRAFT_ASM_UACCESS_H
#include <linux/mm_types.h>
#include <linux/mmap_lock.h>
#include <linux/unaligned.h>
#include <asm/page.h>
#include <asm/extable.h>
unsigned long graft_copy_user(void *to, const void *from, unsigned long n, bool to_user);
static inline __must_check unsigned long raw_copy_from_user(void *to, const void __user *from, unsigned long n) { return graft_copy_user(to, (const void __force *)from, n, false); }
static inline __must_check unsigned long raw_copy_to_user(void __user *to, const void *from, unsigned long n) { return graft_copy_user((void __force *)to, from, n, true); }
#define __get_kernel_nofault(dst, src, type, err_label) do { *((type *)dst) = get_unaligned((type *)(src)); if (0) goto err_label; } while (0)
#define __put_kernel_nofault(dst, src, type, err_label) do { put_unaligned(*((type *)src), (type *)(dst)); if (0) goto err_label; } while (0)
#undef CONFIG_UACCESS_MEMCPY
#define INLINE_COPY_USER
#include <asm-generic/uaccess.h>
#endif
