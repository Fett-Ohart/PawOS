// SPDX-License-Identifier: GPL-2.0-only
/* Linux keeps a list of all page pools for programs that ask about them (net/core/page_pool_user.c). Nobody asks here. */
#include <linux/mutex.h>
#include <net/page_pool/types.h>
#include <net/core/page_pool_priv.h>

DEFINE_MUTEX(page_pools_lock);
int page_pool_list(struct page_pool *p) { return 0; }
void page_pool_detached(struct page_pool *p) { }
void page_pool_unlist(struct page_pool *p) { }
