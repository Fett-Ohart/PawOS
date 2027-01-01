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
#include <linux/irq_work.h>
#include <linux/workqueue.h>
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

/*
 * ---- NT's nonpaged pool, plus a note in front that says how big it was ----
 * For what has no struct page: "virtual" memory, our own notes, and kmalloc when no page can be had right now.
 */

struct note { struct list_head all; void *raw; size_t size; };
#define NOTE(p) ((struct note *)(p) - 1)

struct kmem_cache { unsigned int size, align; void (*ctor)(void *); const char *name; };
kmem_buckets kmalloc_caches[NR_KMALLOC_TYPES]; /* read by Linux's inline code, but only handed back to us */

static LIST_HEAD(pieces); /* handed out and not given back, so that nothing stays behind when the driver goes */
static DEFINE_RAW_SPINLOCK(pieces_lock);

static void *get(size_t size, size_t align)
{
	void *raw, *p;
	unsigned long f;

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
	raw_spin_lock_irqsave(&pieces_lock, f);
	list_add(&NOTE(p)->all, &pieces);
	raw_spin_unlock_irqrestore(&pieces_lock, f);
	return p;
}

static struct page *pages_get(gfp_t gfp, unsigned int order);

static void put(const void *p)
{
	void *raw = NOTE(p)->raw;
	unsigned long f;
	if (!raw) panic("graft: freed twice: %px\n", p);
	raw_spin_lock_irqsave(&pieces_lock, f);
	list_del(&NOTE(p)->all);
	raw_spin_unlock_irqrestore(&pieces_lock, f);
	NOTE(p)->raw = NULL;
	host_free(raw);
}

/*
 * ---- kmalloc: cut from real pages, so that a card can be told where it is ----
 * Eight shelves, 16 bytes to 2 KB, each piece aligned to its size. Anything bigger is whole pages.
 * A page on a shelf keeps in its struct page: lru the shelf's list, private the first free piece,
 * mapping the shelf, __folio_index how many pieces are out.
 */
struct shelf { raw_spinlock_t lock; struct list_head open; };
static struct shelf shelves[8];
static atomic_long_t out = ATOMIC_LONG_INIT(0);
#define SHELF(p) ((struct shelf *)(p)->mapping)
#define SHELF_SIZE(s) (16u << ((s) - shelves))

static void *shelf_get(struct shelf *s, gfp_t gfp)
{
	struct page *p, *extra = NULL;
	unsigned int size = SHELF_SIZE(s), at;
	unsigned long f;
	void *v;

	raw_spin_lock_irqsave(&s->lock, f);
	if (list_empty(&s->open)) {
		raw_spin_unlock_irqrestore(&s->lock, f);
		extra = pages_get(gfp & ~(__GFP_ZERO | __GFP_COMP), 0);
		if (!extra) return NULL;
		v = graft_page_to_virt(extra);
		for (at = 0; at < PAGE_SIZE; at += size) *(void **)(v + at) = at + size < PAGE_SIZE ? v + at + size : NULL;
		extra->private = (unsigned long)v;
		extra->mapping = (void *)s;
		extra->__folio_index = 0;
		raw_spin_lock_irqsave(&s->lock, f);
		list_add(&extra->lru, &s->open);
	}
	p = list_first_entry(&s->open, struct page, lru);
	v = (void *)p->private;
	p->private = *(unsigned long *)v;
	p->__folio_index++;
	if (!p->private) list_del_init(&p->lru);
	raw_spin_unlock_irqrestore(&s->lock, f);
	return v;
}
static void shelf_put(struct shelf *s, struct page *p, void *v)
{
	unsigned long f;
	bool empty;
	raw_spin_lock_irqsave(&s->lock, f);
	if ((void *)p->private == v || !p->__folio_index) panic("graft: freed twice: %px\n", v);
	if (!p->private) list_add(&p->lru, &s->open);
	*(unsigned long *)v = p->private;
	p->private = (unsigned long)v;
	empty = !--p->__folio_index && !list_is_singular(&s->open); /* one empty page may stay */
	if (empty) list_del_init(&p->lru);
	raw_spin_unlock_irqrestore(&s->lock, f);
	if (empty) { p->mapping = NULL; __free_pages(p, 0); }
}

/* Built with GRAFT_LEAKS: remembers who asked for each piece and names, at the end, who never gave it back */
#ifdef GRAFT_LEAKS
static struct { const void *v; unsigned long who; } owners[1 << 17];
static raw_spinlock_t owners_lock = __RAW_SPIN_LOCK_UNLOCKED(owners_lock);
static void owner(const void *v, unsigned long who) /* 0: given back */
{
	unsigned int i = hash_long((unsigned long)v, 17), n = ARRAY_SIZE(owners);
	unsigned long f;
	int spare = -1;
	raw_spin_lock_irqsave(&owners_lock, f);
	for (; n-- && owners[i].v && owners[i].v != v; i = (i + 1) % ARRAY_SIZE(owners)) if (!owners[i].who && spare < 0) spare = i;
	if (owners[i].v != v && spare >= 0) i = spare;
	owners[i].v = v; owners[i].who = who;
	raw_spin_unlock_irqrestore(&owners_lock, f);
}
static void owners_left(void)
{
	unsigned int i;
	for (i = 0; i < ARRAY_SIZE(owners); i++) if (owners[i].who) printk("graft: never given back: %zu bytes, asked for at %lx\n", ksize(owners[i].v), owners[i].who);
}
#else
#define owner(v, who) do { } while (0)
#define owners_left() do { } while (0)
#endif
#define km(n, align, gfp) kmalloc_for(n, align, gfp, _RET_IP_)
static void *kmalloc_for(size_t n, size_t align, gfp_t gfp, unsigned long who)
{
	size_t size = max(n, align);
	void *v;

	if (!n) return ZERO_SIZE_PTR;
	if (size <= PAGE_SIZE / 2) {
		int i = size <= 16 ? 0 : fls(size - 1) - 4;
		v = shelf_get(&shelves[i], gfp);
		size = SHELF_SIZE(&shelves[i]);
	} else if (size <= PAGE_SIZE << 9) {
		struct page *p = pages_get((gfp | __GFP_COMP) & ~__GFP_ZERO, get_order(size));
		v = p ? graft_page_to_virt(p) : NULL;
		size = PAGE_ALIGN(size); /* zeroing all of 2 MB for 1.1 would only cost time */
	} else v = NULL;
	if (!v) return gfp & (__GFP_DMA | __GFP_DMA32) ? NULL : get(n, max(align, 8UL));
	atomic_long_inc(&out); owner(v, who);
	if (gfp & __GFP_ZERO) memset(v, 0, size);
	return v;
}
void kfree(const void *v)
{
	struct page *p;
	if (ZERO_OR_NULL_PTR(v)) return;
	p = graft_virt_to_page(v);
	if (!p) { put(v); return; }
	atomic_long_dec(&out); owner(v, 0);
	p = compound_head(p);
	if (SHELF(p)) shelf_put(SHELF(p), p, (void *)v); else __free_pages(p, compound_order(p));
}
size_t ksize(const void *v)
{
	struct page *p;
	if (ZERO_OR_NULL_PTR(v)) return 0;
	p = graft_virt_to_page(v);
	if (!p) return NOTE(v)->size;
	p = compound_head(p);
	return SHELF(p) ? SHELF_SIZE(SHELF(p)) : PAGE_SIZE << compound_order(p);
}
size_t kmalloc_size_roundup(size_t n) { return !n || n > PAGE_SIZE << 9 ? n : n <= 16 ? 16 : roundup_pow_of_two(n); }

void *__kmalloc_noprof(size_t n, gfp_t f) { return km(n, 8, f); }
void *__kmalloc_node_noprof(size_t n, gfp_t f, int node) { return km(n, 8, f); }
void *__kmalloc_cache_noprof(struct kmem_cache *s, gfp_t f, size_t n) { return km(n, 8, f); }
void *__kmalloc_cache_node_noprof(struct kmem_cache *s, gfp_t f, int node, size_t n) { return km(n, 8, f); }
void *__kmalloc_node_track_caller_noprof(size_t n, gfp_t f, int node, unsigned long c) { return km(n, 8, f); }
void *__kmalloc_large_noprof(size_t n, gfp_t f) { return km(n, 8, f); }
void *__kmalloc_large_node_noprof(size_t n, gfp_t f, int node) { return km(n, 8, f); }
void *krealloc_node_align_noprof(const void *p, size_t n, unsigned long align, gfp_t f, int node)
{
	void *q;
	if (!n) { kfree(p); return ZERO_SIZE_PTR; }
	if (n <= ksize(p) && IS_ALIGNED((unsigned long)p, max(align, 1UL))) return (void *)p;
	q = n > PAGE_SIZE * 8 ? get(n, max(align, 8UL)) : km(n, max(align, 8UL), f);
	if (q && !ZERO_OR_NULL_PTR(p)) { memcpy(q, p, min(n, ksize(p))); kfree(p); }
	return q;
}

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
	void *p = km(s->size, s->align, f);
	if (p && s->ctor) s->ctor(p);
	return p;
}
void *kmem_cache_alloc_lru_noprof(struct kmem_cache *s, struct list_lru *l, gfp_t f) { return kmem_cache_alloc_noprof(s, f); }
void kmem_cache_free(struct kmem_cache *s, void *p) { kfree(p); }
void kfree_sensitive(const void *p) { if (p) { memzero_explicit((void *)p, ksize(p)); kfree(p); } }
void kvfree_atomic(const void *p) { kvfree(p); }
void *kmem_cache_alloc_node_noprof(struct kmem_cache *s, gfp_t f, int node) { return kmem_cache_alloc_noprof(s, f); }
void kmem_cache_free_bulk(struct kmem_cache *s, size_t n, void **p) { while (n--) kfree(p[n]); }
bool kmem_cache_alloc_bulk_noprof(struct kmem_cache *s, gfp_t f, size_t n, void **p)
{
	size_t i;
	for (i = 0; i < n; i++) if (!(p[i] = kmem_cache_alloc_noprof(s, f))) { kmem_cache_free_bulk(s, i, p); return false; }
	return true;
}
unsigned int kmem_cache_size(struct kmem_cache *s) { return s->size; }
void kmem_cache_destroy(struct kmem_cache *s) { if (s) put(s); }

/* A sheaf: pieces fetched beforehand, for code that can't bear a "no memory" halfway through */
struct slab_sheaf { unsigned int size, room; void *objects[]; };
int kmem_cache_refill_sheaf(struct kmem_cache *s, gfp_t f, struct slab_sheaf **sheaf, unsigned int size)
{
	struct slab_sheaf *h = *sheaf;
	if (!h || h->room < size) {
		h = kmalloc(struct_size(h, objects, size), f);
		if (!h) return -ENOMEM;
		h->room = size;
		h->size = 0;
		if (*sheaf) { memcpy(h->objects, (*sheaf)->objects, (*sheaf)->size * sizeof(void *)); h->size = (*sheaf)->size; kfree(*sheaf); }
		*sheaf = h;
	}
	while (h->size < size) {
		void *p = kmem_cache_alloc_noprof(s, f);
		if (!p) return -ENOMEM;
		h->objects[h->size++] = p;
	}
	return 0;
}
void kmem_cache_return_sheaf(struct kmem_cache *s, gfp_t f, struct slab_sheaf *h) { kmem_cache_free_bulk(s, h->size, h->objects); kfree(h); }
struct slab_sheaf *kmem_cache_prefill_sheaf(struct kmem_cache *s, gfp_t f, unsigned int size)
{
	struct slab_sheaf *h = NULL;
	if (kmem_cache_refill_sheaf(s, f, &h, size)) { if (h) kmem_cache_return_sheaf(s, f, h); return NULL; }
	return h;
}
void *kmem_cache_alloc_from_sheaf_noprof(struct kmem_cache *s, gfp_t f, struct slab_sheaf *h) { return h->size ? h->objects[--h->size] : NULL; }
unsigned int kmem_cache_sheaf_size(struct slab_sheaf *h) { return h->size; }

kmem_buckets *kmem_buckets_create(const char *name, slab_flags_t f, unsigned int o, unsigned int u, void (*ctor)(void *)) { return NULL; } /* all share one pool */

/* ---- Pages: blocks of 2 MB from NT, each with its own row of struct page. Smaller ones when memory is chopped up. ---- */

#define BLOCK_PAGES 512
#define ROW_BYTES (BLOCK_PAGES * sizeof(struct page))
struct block {
	struct page pages[BLOCK_PAGES];  /* must come first, and the block is aligned to 64 KB */
	void *va;
	unsigned long pfn;
	struct block *next_hash, *next;
	unsigned int count, free;        /* pages it really has, and those nobody uses */
	bool odd;                        /* some page was once made uncached */
	DECLARE_BITMAP(used, BLOCK_PAGES);
};
#define BLOCK_ALIGN 65536UL
#define BLOCK_OF(p) ((struct block *)((unsigned long)(p) & ~(BLOCK_ALIGN - 1)))

static struct block *blocks, *by_pfn[256];
static DEFINE_SPINLOCK(blocks_lock);
static DEFINE_MUTEX(grow_lock);
static unsigned int pages_free;

/* Many cards reach only the first 4 GB. A driver family that needs little memory sets this and never has to think about it. */
const bool __weak graft_low_memory = false;

static struct block *block_new(u64 max_phys, unsigned int order)
{
	struct block *b;
	unsigned long f;
	int i, n;

	BUILD_BUG_ON(ROW_BYTES > BLOCK_ALIGN / 2);
	BUILD_BUG_ON(sizeof(struct block) > BLOCK_ALIGN);
	b = get(sizeof(*b), BLOCK_ALIGN);
	if (!b) return NULL;
	for (n = BLOCK_PAGES; n >= 32 && n >= 1 << order; n /= 4) if ((b->va = host_block_alloc(n * PAGE_SIZE, max_phys))) break;
	if (!b->va) { printk("graft: NT has no piece of %lu KB left\n", max(32UL, 1UL << order) * PAGE_SIZE / 1024); put(b); return NULL; }
	b->count = n;
	bitmap_set(b->used, n, BLOCK_PAGES - n);
	b->pfn = host_phys(b->va) >> PAGE_SHIFT;
	b->free = n;
	for (i = 0; i < BLOCK_PAGES; i++) atomic_set(&b->pages[i]._mapcount, -1);
	spin_lock_irqsave(&blocks_lock, f);
	pages_free += n;
	b->next = blocks;
	blocks = b;
	b->next_hash = by_pfn[(b->pfn / BLOCK_PAGES) & 255];
	smp_store_release(&by_pfn[(b->pfn / BLOCK_PAGES) & 255], b);
	spin_unlock_irqrestore(&blocks_lock, f);
	return b;
}

/* Under a lock nobody can ask NT for more. So fetch the next block before the last one is full. */
static void grow_fn(struct work_struct *w)
{
	mutex_lock(&grow_lock);
	if (READ_ONCE(pages_free) < 256) block_new(DMA_BIT_MASK(32), 0);
	mutex_unlock(&grow_lock);
}
static DECLARE_WORK(grow_work, grow_fn);
static void grow_soon(struct irq_work *w) { queue_work(system_wq, &grow_work); }
static DEFINE_IRQ_WORK(grow_kick, grow_soon);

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
		pages_free -= n;
		p = &b->pages[i];
	}
	i = pages_free;
	spin_unlock_irqrestore(&blocks_lock, f);
	if (i < 128 && system_wq) irq_work_queue(&grow_kick);
	return p;
}

static struct page *pages_get(gfp_t gfp, unsigned int order)
{
	struct page *p;
	unsigned int i;
	u64 max_phys = graft_low_memory || gfp & (__GFP_DMA32 | __GFP_DMA) ? DMA_BIT_MASK(32) : DMA_BIT_MASK(44); /* 44: the oldest AMD cards see no further */

	if (order > 9) return NULL;
	p = take(order, max_phys);
	if (!p && host_irql() < 2) {
		mutex_lock(&grow_lock);
		p = take(order, max_phys);
		if (!p && block_new(max_phys, order)) p = take(order, max_phys);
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

struct page *alloc_pages_node_noprof(int nid, gfp_t gfp, unsigned int order) { return pages_get(gfp, order); }
void split_page(struct page *p, unsigned int order) { unsigned int i; for (i = 1; i < (1u << order); i++) set_page_count(&p[i], 1); }

static void give_back(struct page *p, unsigned int order)
{
	struct block *b = BLOCK_OF(p);
	unsigned long f;
	spin_lock_irqsave(&blocks_lock, f);
	bitmap_clear(b->used, p - b->pages, 1u << order);
	b->free += 1u << order;
	pages_free += 1u << order;
	spin_unlock_irqrestore(&blocks_lock, f);
}
void __free_pages(struct page *p, unsigned int order) { if (put_page_testzero(p)) give_back(p, order); }
struct page *__alloc_pages_noprof(gfp_t gfp, unsigned int order, int nid, nodemask_t *m) { return pages_get(gfp, order); }
unsigned long alloc_pages_bulk_noprof(gfp_t gfp, int nid, nodemask_t *m, int n, struct page **to) /* fills the empty places */
{
	int i;
	for (i = 0; i < n; i++) if (!to[i] && !(to[i] = pages_get(gfp, 0))) break;
	return i;
}
void free_frozen_pages(struct page *p, unsigned int order) { give_back(p, order); }
void __folio_put(struct folio *f) { give_back(&f->page, folio_order(f)); }
unsigned long get_free_pages_noprof(gfp_t gfp, unsigned int order)
{
	struct page *p = pages_get(gfp, order);
	return p ? (unsigned long)graft_page_to_virt(p) : 0;
}
void free_pages(unsigned long va, unsigned int order) { if (va) __free_pages(graft_virt_to_page((void *)va), order); }

unsigned long graft_page_to_pfn(const struct page *p) { struct block *b = BLOCK_OF(p); return b->pfn + (p - b->pages); }
void *graft_page_to_virt(const struct page *p) { struct block *b = BLOCK_OF(p); return b->va + (p - b->pages) * PAGE_SIZE; }
struct page *graft_pfn_to_page(unsigned long pfn)
{
	struct block *b;
	for (b = smp_load_acquire(&by_pfn[(pfn / BLOCK_PAGES) & 255]); b; b = b->next_hash)
		if (pfn - b->pfn < b->count) return &b->pages[pfn - b->pfn];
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

struct window { struct window *next; void *va, *cookie; size_t size; bool io; struct pages_of *own; };
struct pages_of;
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
void *vmap_pfn(unsigned long *pfns, unsigned int n, pgprot_t prot) /* the same for memory in a card */
{
	unsigned long c = pgprot_val(prot) & _PAGE_CACHE_MASK;
	void *cookie = NULL, *va = host_map_pages((const h_u64 *)pfns, n, !c ? HOST_CACHED : c == _PAGE_PWT ? HOST_WRITECOMBINE : HOST_UNCACHED, &cookie);
	return window_add(va, (size_t)n * PAGE_SIZE, cookie, false);
}
void vunmap(const void *va) { if (va) window_drop((void *)va); }

/*
 * ---- vmalloc: single pages, seen in a row through a window ----
 * Drivers ask for the page behind each piece of it, to tell a card. Under a spinlock none of this works, on Linux neither.
 */
struct pages_of { unsigned int count; struct page *pages[]; };

/* A page seen anywhere but at its own address is seen through a window */
bool is_vmalloc_addr(const void *p)
{
	struct page *g = ZERO_OR_NULL_PTR(p) ? NULL : graft_virt_to_page(p);
	return g && graft_page_to_virt(g) != (void *)((unsigned long)p & PAGE_MASK);
}
int is_vmalloc_or_module_addr(const void *p) { return is_vmalloc_addr(p); }

static struct window *window_of(const void *va)
{
	struct window *w;
	unsigned long f;
	spin_lock_irqsave(&windows_lock, f);
	for (w = windows; w && w->va != va; w = w->next) ;
	spin_unlock_irqrestore(&windows_lock, f);
	return w;
}
static void pages_drop(struct pages_of *o) { unsigned int i; for (i = 0; i < o->count; i++) __free_pages(o->pages[i], 0); put(o); }
static void *vm(size_t size, gfp_t gfp, pgprot_t prot)
{
	unsigned int n = PAGE_ALIGN(size) >> PAGE_SHIFT;
	struct pages_of *o;
	void *va;
	if (!n || size > SZ_1G) return NULL;
	o = get(struct_size(o, pages, n), 8);
	if (!o) return NULL;
	for (; o->count < n; o->count++)
		if (!(o->pages[o->count] = pages_get(gfp & (__GFP_ZERO | __GFP_DMA32), 0))) { pages_drop(o); return NULL; }
	va = vmap(o->pages, n, 0, prot);
	if (!va) { pages_drop(o); return NULL; }
	window_of(va)->own = o;
	return va;
}
void vfree(const void *va)
{
	struct window *w = va ? window_of(va) : NULL;
	struct pages_of *o = w ? w->own : NULL;
	if (!va) return;
	window_drop((void *)va);
	if (o) pages_drop(o);
}
void *vmalloc_noprof(unsigned long n) { return vm(n, 0, PAGE_KERNEL); }
void *vzalloc_noprof(unsigned long n) { return vm(n, __GFP_ZERO, PAGE_KERNEL); }
void *__vmalloc_noprof(unsigned long n, gfp_t f) { return vm(n, f, PAGE_KERNEL); }
void *__vmalloc_node_range_noprof(unsigned long n, unsigned long align, unsigned long a, unsigned long b, gfp_t f,
	pgprot_t p, unsigned long flags, int node, const void *c) { return align > PAGE_SIZE ? NULL : vm(n, f, p); }
void *__kvmalloc_node_noprof(size_t n, unsigned long align, gfp_t f, int node) { return n > PAGE_SIZE * 8 ? vm(n, f, PAGE_KERNEL) : km(n, max(align, 8UL), f); }
void kvfree(const void *p) { if (is_vmalloc_addr(p)) vfree(p); else kfree(p); }
void *kvrealloc_node_align_noprof(const void *p, size_t n, unsigned long align, gfp_t f, int node)
{
	size_t old = ZERO_OR_NULL_PTR(p) ? 0 : is_vmalloc_addr(p) ? window_of(p)->size : ksize(p);
	void *q;
	if (!n) { kvfree(p); return ZERO_SIZE_PTR; }
	if (n <= old) return (void *)p;
	q = __kvmalloc_node_noprof(n, align, f, node);
	if (!q) return NULL;
	if (old) memcpy(q, p, old);
	kvfree(p);
	return q;
}
void *vrealloc_node_align_noprof(const void *p, size_t n, unsigned long align, gfp_t f, int node) { return kvrealloc_node_align_noprof(p, n, align, f, node); }

void *alloc_pages_exact_noprof(size_t n, gfp_t f)
{
	unsigned int order = get_order(n), i, want = PAGE_ALIGN(n) >> PAGE_SHIFT;
	struct page *p = pages_get(f & ~__GFP_COMP, order);
	if (!p) return NULL;
	split_page(p, order);
	for (i = want; i < 1u << order; i++) __free_pages(p + i, 0);
	return graft_page_to_virt(p);
}
void free_pages_exact(void *va, size_t n) { size_t i; for (i = 0; i < PAGE_ALIGN(n); i += PAGE_SIZE) __free_pages(graft_virt_to_page(va + i), 0); }

bool graft_rom_ours(u64 at, u64 size); /* a card's BIOS that we copied for it */
static void __iomem *io(resource_size_t a, unsigned long n, int cache)
{
	void *va;
	if (!a || !n) { printk("graft: REFUSED a window onto address %llx, %lx bytes: the card's window was never given a place\n", a, n); return NULL; } /* NT would stop the PC */
	/* The same rule as in Linux: a driver that wants a window onto everybody's memory has a wrong address */
	if (!host_irql() && host_ram_in(a, n) && !graft_rom_ours(a, n)) { printk("graft: REFUSED a window onto %llx, %lx bytes: that is PawOS's own memory\n", a, n); return NULL; }
	va = host_iomap_as(a, n, cache);
	if (!va) printk("graft: NT refused a window onto %llx, %lx bytes, kind %d\n", a, n, cache);
	return (void __iomem *)window_add(va, n, NULL, true);
}
void __iomem *ioremap(resource_size_t a, unsigned long n) { return io(a, n, HOST_UNCACHED); }
void __iomem *ioremap_uc(resource_size_t a, unsigned long n) { return io(a, n, HOST_UNCACHED); }
void __iomem *ioremap_wc(resource_size_t a, unsigned long n) { return io(a, n, HOST_WRITECOMBINE); }
void __iomem *ioremap_cache(resource_size_t a, unsigned long n) { return io(a, n, HOST_CACHED); }
/*
 * For the first start on a real chip, the option graft.steps=1: every touch of the card's registers goes into the log
 * BEFORE it happens, so the last line names the one that froze the PC. Only files that kernel/include/asm/io.h names do
 * this. The place is counted in bytes from the start of the card's window. The last number leads to the function that
 * asked: how far it stands before graft_step in lxamdgpu.sys or lxnouveau.sys. With interrupts off a line waits in memory for the next quiet moment.
 */
bool graft_steps;
__module_param_call("graft.", steps, &param_ops_bool, &graft_steps, 0, -1, 0);
void graft_step(char kind, const volatile void *p, u64 v, unsigned long from)
{
	static struct { char kind; const volatile void *p; u64 v; } last;
	static unsigned int same, row;
	struct window *w;
	unsigned long f, at = (unsigned long)p;
	unsigned int n = 0;
	bool again;

	spin_lock_irqsave(&windows_lock, f);
	/* whole blocks go through one place or place after place: after eight lines of that the log only counts */
	row = last.kind == kind && (last.p == p || last.p + 4 == p) ? row + 1 : 0;
	again = (last.kind == kind && last.p == p && last.v == v) || row > 8;
	if (again) { same++; last.p = p; last.v = v; }
	else {
		n = same; same = 0; last.kind = kind; last.p = p; last.v = v;
		for (w = windows; w; w = w->next) if (at - (unsigned long)w->va < w->size) { at -= (unsigned long)w->va; break; }
	}
	spin_unlock_irqrestore(&windows_lock, f);
	if (again) return; /* waiting for an answer: one line is enough */
	if (n) printk("  %u times more\n", n);
	if (kind == 'R') printk("R %lx   %lx\n", at, (unsigned long)graft_step - from);
	else printk("%c %lx %llx   %lx\n", kind, at, v, (unsigned long)graft_step - from);
}
void iounmap(volatile void __iomem *p) { if (p) window_drop((void *)p); }
void *memremap(resource_size_t a, size_t n, unsigned long flags) { return (void __force *)io(a, n, flags & MEMREMAP_WB ? HOST_CACHED : HOST_WRITECOMBINE); }
void memunmap(void *p) { iounmap((void __iomem *)p); }

/*
 * A card may read memory past the processors' caches. Such pages must not stay in a cache, at none of their addresses:
 * their usual one is changed here, and a window from vmap gets the kind it asks for.
 */
static int pages_kind(struct page **p, int n, int cache)
{
	void *few[16], **list = few;
	unsigned int i, k, left = 0;
	might_sleep();
	for (; n > 0; n -= k, p += k) {
		k = min_t(unsigned int, n, ARRAY_SIZE(few));
		if (n > ARRAY_SIZE(few) && list == few) {
			void **more = get(512 * sizeof(*more), 8);
			if (more) list = more;
		}
		if (list != few) k = min(n, 512);
		for (i = 0; i < k; i++) {
			list[i] = graft_page_to_virt(p[i]);
			if (cache != HOST_CACHED) WRITE_ONCE(BLOCK_OF(p[i])->odd, true);
		}
		left += host_set_cache(list, k, cache);
	}
	if (list != few) put(list);
	if (left) pr_warn_once("graft: %u pages keep their kind of memory, the card may see old data\n", left);
	return 0;
}
int set_pages_array_uc(struct page **p, int n) { return pages_kind(p, n, HOST_UNCACHED); }
int set_pages_array_wc(struct page **p, int n) { return pages_kind(p, n, HOST_WRITECOMBINE); }
int set_pages_array_wb(struct page **p, int n) { return pages_kind(p, n, HOST_CACHED); }
int set_pages_wb(struct page *p, int n)
{
	int i;
	for (i = 0; i < n; i++) { struct page *one = p + i; pages_kind(&one, 1, HOST_CACHED); }
	return 0;
}
int graft_page_kind(struct page *p) { return host_get_cache(graft_page_to_virt(p)); }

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
	struct page *p = pages_get(gfp | GFP_KERNEL | __GFP_ZERO | (d && d->coherent_dma_mask < DMA_BIT_MASK(44) ? __GFP_DMA32 : 0), get_order(n));
	if (!p) return NULL;
	*a = page_to_phys(p);
	return graft_page_to_virt(p);
}
void dma_free_attrs(struct device *d, size_t n, void *va, dma_addr_t a, unsigned long attrs)
{
	if (va) __free_pages(pfn_to_page(a >> PAGE_SHIFT), get_order(n));
}
struct page *dma_alloc_pages(struct device *d, size_t n, dma_addr_t *a, enum dma_data_direction dir, gfp_t gfp)
{
	void *va = dma_alloc_attrs(d, n, a, gfp, 0);
	return va ? pfn_to_page(*a >> PAGE_SHIFT) : NULL;
}
void dma_free_pages(struct device *d, size_t n, struct page *p, dma_addr_t a, enum dma_data_direction dir) { __free_pages(p, get_order(n)); }
struct dma_kept { size_t n; void *va; dma_addr_t a; };
static void dma_let_go(struct device *d, void *res) { struct dma_kept *k = res; dma_free_attrs(d, k->n, k->va, k->a, 0); }
void *dmam_alloc_attrs(struct device *d, size_t n, dma_addr_t *a, gfp_t gfp, unsigned long attrs)
{
	struct dma_kept *k = devres_alloc(dma_let_go, sizeof(*k), gfp);
	if (!k) return NULL;
	k->n = n;
	k->va = dma_alloc_attrs(d, n, a, gfp, attrs);
	if (!k->va) { devres_free(k); return NULL; }
	k->a = *a;
	devres_add(d, k);
	return k->va;
}
dma_addr_t dma_map_page_attrs(struct device *d, struct page *p, size_t off, size_t n, enum dma_data_direction dir, unsigned long attrs)
{
	dma_addr_t a = page_to_phys(p) + off;
	if (d->dma_mask && a + n - 1 > *d->dma_mask) { dev_err_once(d, "can't reach memory at %llx\n", a); return DMA_MAPPING_ERROR; }
	return a;
}
dma_addr_t dma_map_phys(struct device *d, phys_addr_t at, size_t n, enum dma_data_direction dir, unsigned long attrs)
{
	return dma_map_page_attrs(d, phys_to_page(at), offset_in_page(at), n, dir, attrs);
}
void dma_unmap_phys(struct device *d, dma_addr_t a, size_t n, enum dma_data_direction dir, unsigned long attrs) { }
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
/* Card and processor see the same memory on a PC, caches and all */
void __dma_sync_single_for_cpu(struct device *d, dma_addr_t a, size_t n, enum dma_data_direction dir) { }
void __dma_sync_single_for_device(struct device *d, dma_addr_t a, size_t n, enum dma_data_direction dir) { }
void __dma_sync_sg_for_cpu(struct device *d, struct scatterlist *s, int n, enum dma_data_direction dir) { }
void __dma_sync_sg_for_device(struct device *d, struct scatterlist *s, int n, enum dma_data_direction dir) { }
bool __dma_need_sync(struct device *d, dma_addr_t a) { return false; }
size_t dma_max_mapping_size(struct device *d) { return SIZE_MAX; }

/* ---- Bookkeeping that Linux's memory manager would do ---- */

struct pglist_data contig_page_data; /* read for its page count, to limit how much the graphics core keeps in stock */
void mod_node_page_state(struct pglist_data *n, enum node_stat_item i, long by) { }
atomic_long_t _totalram_pages;
s32 vm_committed_as_batch = 32;
DEFINE_STATIC_KEY_FALSE(init_on_free);

void check_move_unevictable_folios(struct folio_batch *b) { } /* back onto the list of what may be swapped out: we have none, nothing is ever swapped */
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
	int i;
	for (i = 0; i < ARRAY_SIZE(shelves); i++) { raw_spin_lock_init(&shelves[i].lock); INIT_LIST_HEAD(&shelves[i].open); }
	atomic_long_set(&_totalram_pages, host_ram_pages());
	atomic_long_set(&contig_page_data.node_zones[ZONE_NORMAL].managed_pages, host_ram_pages());
	return graft_percpu_init();
}
void graft_mm_end(void)
{
	struct block *b, *n;
	struct note *e, *m;
	unsigned int c, pages = 0, left = 0;
	size_t bytes = 0;
	owners_left();
	for (c = 0; c < ARRAY_SIZE(shelves); c++)
		while (!list_empty(&shelves[c].open)) {
			struct page *p = list_first_entry(&shelves[c].open, struct page, lru);
			list_del_init(&p->lru);
			if (!p->__folio_index) __free_pages(p, 0);
		}
	memset(by_pfn, 0, sizeof(by_pfn)); /* from here on everything left is NT's pool */
	for (b = blocks; b; b = n) { n = b->next; pages += b->count - b->free;
		for (c = 0; b->odd && c < b->count; c++) { /* NT gets it back as it was */
			void *va = b->va + c * PAGE_SIZE;
			if (host_get_cache(va) > HOST_CACHED) host_set_cache(&va, 1, HOST_CACHED);
		}
		host_block_free(b->va); put(b); }
	blocks = NULL;
	if (windows) printk("graft: a window onto device memory is still open\n");
	for (c = 0; c < min(host_cpu_count(), NR_CPUS); c++) put((void *)(__per_cpu_start + __per_cpu_offset[c]));
	list_for_each_entry_safe(e, m, &pieces, all) { left++; bytes += e->size; put(e + 1); }
	printk("graft: gone. Left behind and cleaned up: %ld small pieces, %u big ones (%zu bytes), %u pages in all\n", atomic_long_read(&out), left, bytes, pages);
}
