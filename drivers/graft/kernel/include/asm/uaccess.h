/* Copies to and from "user space". So far only our own kernel code asks, so they are plain copies. */
#ifndef _GRAFT_ASM_UACCESS_H
#define _GRAFT_ASM_UACCESS_H
#include <linux/mm_types.h>
#include <linux/mmap_lock.h>
#include <asm/page.h>
#include <asm/extable.h>
#include <asm-generic/uaccess.h>
#endif
