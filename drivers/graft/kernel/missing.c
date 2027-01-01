// SPDX-License-Identifier: GPL-2.0-only
/*
 * Words the Linux files mention but that nobody has needed so far, mostly for ordinary programs that
 * open the graphics card themselves. Using one writes "MISSING WORD" to the log. The next driver
 * will move some of these into real code (a real one elsewhere wins over the one here). No Linux headers here, so the types don't get in the way.
 */
void graft_missing(const char *name);
#define NOTHING(n) __attribute__((weak)) long n(void) { graft_missing(#n); return 0; }    /* NULL, or no answer wanted */
#define REFUSE(n)  __attribute__((weak)) long n(void) { graft_missing(#n); return -38; }  /* -ENOSYS */

NOTHING(KSTK_ESP) NOTHING(__mm_reset_vma_seqcounts) NOTHING(__percpu_counter_sum) NOTHING(percpu_counter_add_batch)
NOTHING(percpu_counter_sync) NOTHING(__seq_puts) NOTHING(seq_printf) NOTHING(seq_write) NOTHING(mangle_path) NOTHING(time64_to_tm)
NOTHING(access_process_vm)
NOTHING(get_task_mm) NOTHING(mmput) NOTHING(iov_iter_advance) NOTHING(kmem_dump_obj) NOTHING(vmalloc_dump_obj)
NOTHING(mm_compute_batch) NOTHING(unpin_user_page) NOTHING(strnlen_user)
REFUSE(__mm_populate) REFUSE(d_path) REFUSE(dentry_open) REFUSE(do_mmap)
REFUSE(dynamic_dname) REFUSE(file_path) REFUSE(iov_iter_extract_pages) REFUSE(memory_read_from_buffer)
REFUSE(proc_dointvec) REFUSE(proc_dointvec_minmax) REFUSE(proc_doulongvec_minmax)
/* Memory of ordinary programs, and memory that goes to the disk */
NOTHING(__copy_remote_mm_str) NOTHING(__folio_lock) NOTHING(folio_unlock) NOTHING(folio_clear_dirty_for_io) REFUSE(shmem_write_folio)
NOTHING(do_munmap) NOTHING(file_update_time) NOTHING(invalidate_mapping_pages) NOTHING(is_free_buddy_page)
REFUSE(map_discontig_kernel_pages_complete) REFUSE(map_discontig_kernel_pages_prepare) REFUSE(map_kernel_pages_complete) REFUSE(map_kernel_pages_prepare)
REFUSE(remap_pfn_range_complete) REFUSE(remap_pfn_range_prepare) REFUSE(simple_ioremap_prepare) REFUSE(mmap_prepare_validate) REFUSE(mm_get_unmapped_area)
NOTHING(seq_mangle_path) NOTHING(zap_vma_range)
NOTHING(seq_putc)
/* Nouveau: sleep */
NOTHING(pci_ignore_hotplug)
