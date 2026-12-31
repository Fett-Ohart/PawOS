// SPDX-License-Identifier: GPL-2.0-only
/*
 * Memory: kmalloc, whole pages, and windows onto device memory.
 */
#include <linux/mm.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/gfp.h>
#include <linux/percpu.h>
#include <linux/io.h>
#include <linux/folio_batch.h>
#include <linux/shrinker.h>
#include <linux/dma-mapping.h>
#include <linux/scatterlist.h>
#include <linux/hash.h>
#include <linux/jump_label.h>
#include <graft/host.h>
#include "mm/internal.h"

/* ---- The compiler calls these by itself ---- */

#undef memcpy
#undef memset
#undef memmove
void *memcpy(void *d, const void *s, size_t n)
{
	void *r = d;
	size_t q = n >> 3;
	n &= 7;
	asm volatile("rep movsq" : "+D"(d), "+S"(s), "+c"(q) : : "memory");
	asm volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
	return r;
}
void *memset(void *d, int c, size_t n)
{
	void *r = d;
	size_t q = n >> 3;
	n &= 7;
	asm volatile("rep stosq" : "+D"(d), "+c"(q) : "a"((u8)c * 0x0101010101010101ULL) : "memory");
	asm volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory");
	return r;
}
void *memmove(void *d, const void *s, size_t n)
{
	u8 *a = d;
	const u8 *b = s;
	if (a <= b || a >= b + n) return memcpy(d, s, n);
	while (n--) { asm volatile("" : : : "memory"); a[n] = b[n]; }
	return d;
}
void memcpy_fromio(void *d, const volatile void __iomem *s, size_t n) { memcpy(d, (const void *)s, n); }
void memcpy_toio(volatile void __iomem *d, const void *s, size_t n) { memcpy((void *)d, s, n); }
void memset_io(volatile void __iomem *d, int c, size_t n) { memset((void *)d, c, n); }

/* ---- kmalloc: NT's nonpaged pool, plus a note in front that says how big it was ---- */

struct note { void *raw; size_t size; };
#define NOTE(p) ((struct note *)(p) - 1)

struct kmem_cache { unsigned int size, align; void (*ctor)(void *); const char *name; };
kmem_buckets kmalloc_caches[NR_KMALLOC_TYPES]; /* read by Linux's inline code, but only handed back to us */

static void *get(size_t size, size_t align)
{
	void *raw, *p;

	if (!size) return ZERO_SIZE_PTR;
	if (size > KMALLOC_MAX_SIZE * 64UL) return NULL;
	/* Linux promises: a power of two starts at a multiple of itself (up to a page is enough here) */
	if (is_power_of_2(size)) align = max(align, min(size, PAGE_SIZE));
	align = max(align, sizeof(struct note));
	raw = host_alloc(size + align + sizeof(struct note));
	if (!raw) return NULL;
	p = PTR_ALIGN(raw + sizeof(struct note), align);
	NOTE(p)->raw = raw;
	NOTE(p)->size = size;
	return p;
}

void kfree(const void *p)
{
	void *raw;
	if (ZERO_OR_NULL_PTR(p)) return;
	raw = NOTE(p)->raw;
	if (!raw) panic("graft: freed twice: %px\n", p);
	NOTE(p)->raw = NULL;
	host_free(raw);
}
size_t ksize(const void *p) { return ZERO_OR_NULL_PTR(p) ? 0 : NOTE(p)->size; }
size_t kmalloc_size_roundup(size_t n) { return n; }

void *__kmalloc_noprof(size_t n, gfp_t f) { return get(n, 8); }
void *__kmalloc_node_noprof(size_t n, gfp_t f, int node) { return get(n, 8); }
void *__kmalloc_cache_noprof(struct kmem_cache *s, gfp_t f, size_t n) { return get(n, 8); }
void *__kmalloc_cache_node_noprof(struct kmem_cache *s, gfp_t f, int node, size_t n) { return get(n, 8); }
void *__kmalloc_node_track_caller_noprof(size_t n, gfp_t f, int node, unsigned long c) { return get(n, 8); }
void *__kmalloc_large_noprof(size_t n, gfp_t f) { return get(n, 8); }
void *__kmalloc_large_node_noprof(size_t n, gfp_t f, int node) { return get(n, 8); }
void *krealloc_node_align_noprof(const void *p, size_t n, unsigned long align, gfp_t f, int node)
{
	void *q;
	if (!n) { kfree(p); return ZERO_SIZE_PTR; }
	if (!ZERO_OR_NULL_PTR(p) && n <= NOTE(p)->size) { NOTE(p)->size = n; return (void *)p; }
	q = get(n, max(align, 8UL));
	if (q && !ZERO_OR_NULL_PTR(p)) { memcpy(q, p, NOTE(p)->size); kfree(p); }
	return q;
}
void *__kvmalloc_node_noprof(size_t n, unsigned long align, gfp_t f, int node) { return get(n, max(align, 8UL)); }
void *kvrealloc_node_align_noprof(const void *p, size_t n, unsigned long align, gfp_t f, int node) { return krealloc_node_align_noprof(p, n, align, f, node); }
void kvfree(const void *p) { kfree(p); }

struct kmem_cache *__kmem_cache_create_args(const char *name, unsigned int size, struct kmem_cache_args *a, slab_flags_t f)
{
	struct kmem_cache *s = get(sizeof(*s), 8);
	if (!s) return NULL;
	s->size = size;
	s->align = max(a->align, (f & SLAB_HWCACHE_ALIGN) ? 64u : 8u);
	s->ctor = a->ctor;
	s->name = name;
	return s;
}
void *kmem_cache_alloc_noprof(struct kmem_cache *s, gfp_t f)
{
	void *p = get(s->size, s->align);
	if (p && s->ctor) s->ctor(p);
	return p;
}
void *kmem_cache_alloc_lru_noprof(struct kmem_cache *s, struct list_lru *l, gfp_t f) { return kmem_cache_alloc_noprof(s, f); }
void kmem_cache_free(struct kmem_cache *s, void *p) { kfree(p); }
unsigned int kmem_cache_size(struct kmem_cache *s) { return s->size; }
void kmem_cache_destroy(struct kmem_cache *s) { kfree(s); }

kmem_buckets *kmem_buckets_create(const char *name, slab_flags_t f, unsigned int o, unsigned int u, void (*ctor)(void *)) { return NULL; } /* all share one pool */

/* "Virtual" allocations are the same thing here, only page aligned. NT's pool has no size worry at our scale. */
void *vmalloc_noprof(unsigned long n) { return get(PAGE_ALIGN(n), PAGE_SIZE); }
void *vzalloc_noprof(unsigned long n) { return vmalloc_noprof(n); }
void *__vmalloc_noprof(unsigned long n, gfp_t f) { return vmalloc_noprof(n); }
void *__vmalloc_node_range_noprof(unsigned long n, unsigned long align, unsigned long a, unsigned long b, gfp_t f,
	pgprot_t p, unsigned long flags, int node, const void *c) { return get(PAGE_ALIGN(n), max(align, PAGE_SIZE)); }
void *vrealloc_node_align_noprof(const void *p, size_t n, unsigned long align, gfp_t f, int node) { return krealloc_node_align_noprof(p, n, align, f, node); }
void vfree(const void *p) { kfree(p); }
bool is_vmalloc_addr(const void *p) { return false; }
int is_vmalloc_or_module_addr(const void *p) { return 0; }

/* ---- Pages: blocks of 2 MB from NT, each with its own row of struct page ---- */

#define BLOCK_PAGES 512
#define ROW_BYTES (BLOCK_PAGES * sizeof(struct page))
struct block {
	struct page pages[BLOCK_PAGES];  /* must come first, and the block is aligned to 64 KB */
	void *va;
	unsigned long pfn;
	struct block *next_hash, *next;
	unsigned int free;
	DECLARE_BITMAP(used, BLOCK_PAGES);
};
#define BLOCK_ALIGN 65536UL
#define BLOCK_OF(p) ((struct block *)((unsigned long)(p) & ~(BLOCK_ALIGN - 1)))

static struct block *blocks, *by_pfn[256];
static DEFINE_SPINLOCK(blocks_lock);
static DEFINE_MUTEX(grow_lock);

static struct block *block_new(u64 max_phys)
{
	struct block *b;
	unsigned long f;
	int i;

	BUILD_BUG_ON(ROW_BYTES > BLOCK_ALIGN / 2);
	BUILD_BUG_ON(sizeof(struct block) > BLOCK_ALIGN);
	b = get(sizeof(*b), BLOCK_ALIGN);
	if (!b) return NULL;
	b->va = host_block_alloc(BLOCK_PAGES * PAGE_SIZE, max_phys);
	if (!b->va) { printk("graft: NT has no whole 2 MB block left\n"); kfree(b); return NULL; }
	b->pfn = host_phys(b->va) >> PAGE_SHIFT;
	b->free = BLOCK_PAGES;
	for (i = 0; i < BLOCK_PAGES; i++) atomic_set(&b->pages[i]._mapcount, -1);
	spin_lock_irqsave(&blocks_lock, f);
	b->next = blocks;
	blocks = b;
	b->next_hash = by_pfn[(b->pfn / BLOCK_PAGES) & 255];
	smp_store_release(&by_pfn[(b->pfn / BLOCK_PAGES) & 255], b);
	spin_unlock_irqrestore(&blocks_lock, f);
	return b;
}

static struct page *take(unsigned int order, u64 max_phys)
{
	unsigned int n = 1u << order;
	struct block *b;
	struct page *p = NULL;
	unsigned long f, i;

	spin_lock_irqsave(&blocks_lock, f);
	for (b = blocks; b && !p; b = b->next) {
		if (b->free < n || (u64)b->pfn << PAGE_SHIFT > max_phys) continue;
		i = bitmap_find_next_zero_area(b->used, BLOCK_PAGES, 0, n, n - 1);
		if (i >= BLOCK_PAGES) continue;
		bitmap_set(b->used, i, n);
		b->free -= n;
		p = &b->pages[i];
	}
	spin_unlock_irqrestore(&blocks_lock, f);
	return p;
}

struct page *__alloc_pages_noprof(gfp_t gfp, unsigned int order, int nid, nodemask_t *mask)
{
	struct page *p;
	unsigned int i;
	u64 max_phys = gfp & (__GFP_DMA32 | __GFP_DMA) ? DMA_BIT_MASK(32) : DMA_BIT_MASK(44); /* 44: the oldest AMD cards see no further */

	if (order > 9) return NULL;
	p = take(order, max_phys);
	if (!p && host_irql() < 2) {
		mutex_lock(&grow_lock);
		p = take(order, max_phys);
		if (!p && block_new(max_phys)) p = take(order, max_phys);
		mutex_unlock(&grow_lock);
	}
	if (!p) return NULL;
	for (i = 0; i < (1u << order); i++) {
		memset(&p[i], 0, sizeof(*p));
		atomic_set(&p[i]._mapcount, -1);
		INIT_LIST_HEAD(&p[i].lru);
	}
	set_page_count(p, 1);
	if ((gfp & __GFP_COMP) && order) {
		__SetPageHead(p);
		for (i = 1; i < (1u << order); i++) set_compound_head(&p[i], p, order);
		prep_compound_head(p, order);
	}
	if (gfp & __GFP_ZERO) memset(graft_page_to_virt(p), 0, PAGE_SIZE << order);
	return p;
}

struct page *alloc_pages_node_noprof(int nid, gfp_t gfp, unsigned int order) { return __alloc_pages_noprof(gfp, order, nid, NULL); }
void split_page(struct page *p, unsigned int order) { unsigned int i; for (i = 1; i < (1u << order); i++) set_page_count(&p[i], 1); }

static void give_back(struct page *p, unsigned int order)
{
	struct block *b = BLOCK_OF(p);
	unsigned long f;
	spin_lock_irqsave(&blocks_lock, f);
	bitmap_clear(b->used, p - b->pages, 1u << order);
	b->free += 1u << order;
	spin_unlock_irqrestore(&blocks_lock, f);
}
void __free_pages(struct page *p, unsigned int order) { if (put_page_testzero(p)) give_back(p, order); }
void __folio_put(struct folio *f) { give_back(&f->page, folio_order(f)); }
unsigned long get_free_pages_noprof(gfp_t gfp, unsigned int order)
{
	struct page *p = __alloc_pages_noprof(gfp, order, 0, NULL);
	return p ? (unsigned long)graft_page_to_virt(p) : 0;
}
void free_pages(unsigned long va, unsigned int order) { if (va) __free_pages(graft_virt_to_page((void *)va), order); }

unsigned long graft_page_to_pfn(const struct page *p) { struct block *b = BLOCK_OF(p); return b->pfn + (p - b->pages); }
void *graft_page_to_virt(const struct page *p) { struct block *b = BLOCK_OF(p); return b->va + (p - b->pages) * PAGE_SIZE; }
struct page *graft_pfn_to_page(unsigned long pfn)
{
	struct block *b;
	for (b = smp_load_acquire(&by_pfn[(pfn / BLOCK_PAGES) & 255]); b; b = b->next_hash)
		if (pfn - b->pfn < BLOCK_PAGES) return &b->pages[pfn - b->pfn];
	return NULL;
}
int graft_pfn_valid(unsigned long pfn) { return graft_pfn_to_page(pfn) != NULL; }
unsigned long graft_virt_to_phys(const volatile void *p) { return host_phys((void *)p); }
void *graft_phys_to_virt(unsigned long a)
{
	struct page *p = graft_pfn_to_page(a >> PAGE_SHIFT);
	if (!p) panic("graft: no address for real memory %lx\n", a);
	return graft_page_to_virt(p) + offset_in_page(a);
}
struct page *graft_virt_to_page(const volatile void *p) { return graft_pfn_to_page(host_phys((void *)p) >> PAGE_SHIFT); }
struct page *vmalloc_to_page(const void *p) { return graft_virt_to_page(p); }

/* ---- Windows: several pages in a row, or device memory ---- */

pteval_t __default_kernel_pte_mask = ~0UL;
unsigned long cachemode2protval(enum page_cache_mode m)
{
	return m == _PAGE_CACHE_MODE_WB ? 0 : m == _PAGE_CACHE_MODE_WC ? _PAGE_PWT : m == _PAGE_CACHE_MODE_UC_MINUS ? _PAGE_PCD : _PAGE_PCD | _PAGE_PWT;
}
pgprot_t pgprot_writecombine(pgprot_t p) { return __pgprot((pgprot_val(p) & ~_PAGE_CACHE_MASK) | cachemode2protval(_PAGE_CACHE_MODE_WC)); }
pgprot_t vm_get_page_prot(unsigned long f) { return PAGE_KERNEL; }

struct window { struct window *next; void *va, *cookie; size_t size; bool io; };
static struct window *windows;
static DEFINE_SPINLOCK(windows_lock);

static void *window_add(void *va, size_t size, void *cookie, bool io)
{
	struct window *w;
	unsigned long f;
	if (!va) return NULL;
	w = get(sizeof(*w), 8);
	if (!w) panic("graft: out of memory\n");
	*w = (struct window){ .va = va, .cookie = cookie, .size = size, .io = io };
	spin_lock_irqsave(&windows_lock, f);
	w->next = windows;
	windows = w;
	spin_unlock_irqrestore(&windows_lock, f);
	return va;
}
static void window_drop(void *va)
{
	struct window **p, *w;
	unsigned long f;
	va = (void *)((unsigned long)va & PAGE_MASK);
	spin_lock_irqsave(&windows_lock, f);
	for (p = &windows; (w = *p) && ((unsigned long)w->va & PAGE_MASK) != (unsigned long)va; p = &w->next) ;
	if (w) *p = w->next;
	spin_unlock_irqrestore(&windows_lock, f);
	if (!w) { pr_err("graft: closing a window that isn't open: %px\n", va); return; }
	if (w->io) host_iounmap(w->va, w->size); else host_unmap_pages(w->va, w->cookie);
	kfree(w);
}

void *vmap(struct page **pages, unsigned int n, unsigned long flags, pgprot_t prot)
{
	unsigned long c = pgprot_val(prot) & _PAGE_CACHE_MASK;
	u64 *pfns = get(n * sizeof(*pfns), 8);
	void *va, *cookie = NULL;
	unsigned int i;
	if (!pfns) return NULL;
	for (i = 0; i < n; i++) pfns[i] = page_to_pfn(pages[i]);
	va = host_map_pages(pfns, n, !c ? HOST_CACHED : c == _PAGE_PWT ? HOST_WRITECOMBINE : HOST_UNCACHED, &cookie);
	kfree(pfns);
	return window_add(va, (size_t)n * PAGE_SIZE, cookie, false);
}
void vunmap(const void *va) { if (va) window_drop((void *)va); }

static void __iomem *io(resource_size_t a, unsigned long n, int cache)
{
	void *va = host_iomap_as(a, n, cache);
	if (!va) printk("graft: NT refused a window onto %llx, %lx bytes, kind %d\n", a, n, cache);
	return (void __iomem *)window_add(va, n, NULL, true);
}
void __iomem *ioremap(resource_size_t a, unsigned long n) { return io(a, n, HOST_UNCACHED); }
void __iomem *ioremap_uc(resource_size_t a, unsigned long n) { return io(a, n, HOST_UNCACHED); }
void __iomem *ioremap_wc(resource_size_t a, unsigned long n) { return io(a, n, HOST_WRITECOMBINE); }
void __iomem *ioremap_cache(resource_size_t a, unsigned long n) { return io(a, n, HOST_CACHED); }
void iounmap(volatile void __iomem *p) { if (p) window_drop((void *)p); }
void *memremap(resource_size_t a, size_t n, unsigned long flags) { return (void __force *)io(a, n, flags & MEMREMAP_WB ? HOST_CACHED : HOST_WRITECOMBINE); }
void memunmap(void *p) { iounmap((void __iomem *)p); }

/* NODS: on real hardware pages the card reads past the cache must change their type here.
 * QEMU doesn't care. An AMD card would. */
int set_pages_array_uc(struct page **p, int n) { return 0; }
int set_pages_array_wc(struct page **p, int n) { return 0; }
int set_pages_array_wb(struct page **p, int n) { return 0; }
int set_pages_wb(struct page *p, int n) { return 0; }

/* ---- Per-CPU data: one copy of Linux's section for each processor, with spare room behind it ---- */

extern char __per_cpu_start[], __per_cpu_end[];
#define SPARE 65536
static unsigned long spare_used;

int graft_percpu_init(void)
{
	size_t fixed = ALIGN(__per_cpu_end - __per_cpu_start, 64);
	int c;
	spare_used = fixed;
	for (c = 0; c < min(host_cpu_count(), NR_CPUS); c++) {
		void *copy = get(fixed + SPARE, PAGE_SIZE);
		if (!copy) return -ENOMEM;
		memcpy(copy, __per_cpu_start, __per_cpu_end - __per_cpu_start);
		__per_cpu_offset[c] = (unsigned long)copy - (unsigned long)__per_cpu_start;
	}
	return 0;
}
void __percpu *pcpu_alloc_noprof(size_t size, size_t align, bool reserved, gfp_t gfp)
{
	unsigned long at, f, limit = ALIGN(__per_cpu_end - __per_cpu_start, 64) + SPARE;
	spin_lock_irqsave(&blocks_lock, f);
	at = ALIGN(spare_used, max(align, 8UL));
	if (at + size <= limit) spare_used = at + size; else at = 0;
	spin_unlock_irqrestore(&blocks_lock, f);
	return at ? (void __percpu *)(__per_cpu_start + at) : NULL;
}
void free_percpu(void __percpu *p) { } /* the room is not used again; few drivers ask, and once each */

/* ---- DMA: the card sees memory where it is ---- */

void *dma_alloc_attrs(struct device *d, size_t n, dma_addr_t *a, gfp_t gfp, unsigned long attrs)
{
	struct page *p = __alloc_pages_noprof(gfp | GFP_KERNEL | __GFP_ZERO, get_order(n), 0, NULL);
	if (!p) return NULL;
	*a = page_to_phys(p);
	return graft_page_to_virt(p);
}
void dma_free_attrs(struct device *d, size_t n, void *va, dma_addr_t a, unsigned long attrs)
{
	if (va) __free_pages(pfn_to_page(a >> PAGE_SHIFT), get_order(n));
}
dma_addr_t dma_map_page_attrs(struct device *d, struct page *p, size_t off, size_t n, enum dma_data_direction dir, unsigned long attrs)
{
	return page_to_phys(p) + off;
}
void dma_unmap_page_attrs(struct device *d, dma_addr_t a, size_t n, enum dma_data_direction dir, unsigned long attrs) { }
int dma_map_sgtable(struct device *d, struct sg_table *t, enum dma_data_direction dir, unsigned long attrs)
{
	struct scatterlist *s;
	int i;
	for_each_sgtable_sg(t, s, i) { s->dma_address = sg_phys(s); sg_dma_len(s) = s->length; }
	t->nents = t->orig_nents;
	return 0;
}
void dma_unmap_sg_attrs(struct device *d, struct scatterlist *s, int n, enum dma_data_direction dir, unsigned long attrs) { }
size_t dma_max_mapping_size(struct device *d) { return SIZE_MAX; }

/* ---- Bookkeeping that Linux's memory manager would do ---- */

struct pglist_data contig_page_data; /* read for its page count, to limit how much the graphics core keeps in stock */
void mod_node_page_state(struct pglist_data *n, enum node_stat_item i, long by) { }
atomic_long_t _totalram_pages;
s32 vm_committed_as_batch = 32;
DEFINE_STATIC_KEY_FALSE(init_on_free);

void __folio_batch_release(struct folio_batch *b) { int i; for (i = 0; i < b->nr; i++) folio_put(b->folios[i]); b->nr = 0; }
void folio_mark_accessed(struct folio *f) { }
bool folio_mark_dirty(struct folio *f) { return false; }
bool set_page_dirty(struct page *p) { return false; }
void mark_page_accessed(struct page *p) { }
struct shrinker *shrinker_alloc(unsigned int flags, const char *fmt, ...) { return kzalloc(sizeof(struct shrinker), GFP_KERNEL); }
void shrinker_register(struct shrinker *s) { } /* NT never asks us to give memory back */
void shrinker_free(struct shrinker *s) { kfree(s); }
void si_meminfo(struct sysinfo *i) { memset(i, 0, sizeof(*i)); i->totalram = i->freeram = host_ram_pages(); i->mem_unit = PAGE_SIZE; }

bool current_is_kswapd(void) { return false; }
int graft_mm_init(void)
{
	atomic_long_set(&_totalram_pages, host_ram_pages());
	atomic_long_set(&contig_page_data.node_zones[ZONE_NORMAL].managed_pages, host_ram_pages());
	return graft_percpu_init();
}
