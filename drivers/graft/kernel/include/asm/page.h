/* Memory comes from NT, so there is no straight line between addresses and pages. We look it up. */
#ifndef _ASM_X86_PAGE_H
#define _ASM_X86_PAGE_H
#define _ASM_X86_PAGE_64_H
#include <linux/types.h>
#include <asm/page_types.h>
#include <asm/page_64_types.h>
#ifndef __ASSEMBLY__
#include <asm/cpufeatures.h>
#include <asm/alternative.h>
#include <linux/range.h>
struct page;
void *memset(void *, int, __kernel_size_t);
void *memcpy(void *, const void *, __kernel_size_t);
extern unsigned long max_pfn;
unsigned long graft_virt_to_phys(const volatile void *p);
void *graft_phys_to_virt(unsigned long phys);
struct page *graft_virt_to_page(const volatile void *p);
struct page *graft_pfn_to_page(unsigned long pfn);
unsigned long graft_page_to_pfn(const struct page *page);
void *graft_page_to_virt(const struct page *page);
int graft_pfn_valid(unsigned long pfn);
#define clear_page(p) memset((p), 0, PAGE_SIZE)
#define copy_page(t, f) memcpy((t), (f), PAGE_SIZE)
#define clear_user_page(p, v, pg) clear_page(p)
#define copy_user_page(t, f, v, pg) copy_page(t, f)
#define __pa(x) graft_virt_to_phys((const volatile void *)(x))
#define __pa_nodebug(x) __pa(x)
#define __pa_symbol(x) __pa(x)
#define __va(x) graft_phys_to_virt((unsigned long)(x))
#define virt_to_page(k) graft_virt_to_page((const volatile void *)(k))
#define page_to_virt(p) graft_page_to_virt(p)
#define virt_addr_valid(k) (graft_virt_to_page((const volatile void *)(k)) != NULL)
#define pfn_to_kaddr(p) __va((p) << PAGE_SHIFT)
#define pfn_valid(p) graft_pfn_valid(p)
static __always_inline u64 __canonical_address(u64 v, u8 b) { return ((s64)v << (64 - b)) >> (64 - b); }
static __always_inline u64 __is_canonical_address(u64 v, u8 b) { return __canonical_address(v, b) == v; }
#include <linux/pfn.h>
#define __phys_to_pfn(a) PHYS_PFN(a)
#define __pfn_to_phys(p) PFN_PHYS(p)
#define __pfn_to_page(p) graft_pfn_to_page(p)
#define __page_to_pfn(p) graft_page_to_pfn(p)
#define page_to_pfn(p) graft_page_to_pfn(p)
#define pfn_to_page(p) graft_pfn_to_page(p)
#define page_to_phys(p) PFN_PHYS(page_to_pfn(p))
#define phys_to_page(a) pfn_to_page(PHYS_PFN(a))
static __always_inline unsigned long task_size_max(void) { return (1ul << 47) - PAGE_SIZE; }
#endif
#include <asm-generic/getorder.h>
#endif
