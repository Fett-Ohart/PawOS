// SPDX-License-Identifier: GPL-2.0-only
/*
 * Words the Linux files mention but that nobody has needed so far, mostly for ordinary programs that
 * open the graphics card themselves. Using one writes "MISSING WORD" to the log. The next driver
 * will move some of these into real code. No Linux headers here, so the types don't get in the way.
 */
void graft_missing(const char *name);
#define NOTHING(n) long n(void) { graft_missing(#n); return 0; }    /* NULL, or no answer wanted */
#define REFUSE(n)  long n(void) { graft_missing(#n); return -38; }  /* -ENOSYS */

NOTHING(KSTK_ESP) NOTHING(__mm_reset_vma_seqcounts) NOTHING(__percpu_counter_sum) NOTHING(percpu_counter_add_batch)
NOTHING(percpu_counter_sync) NOTHING(__seq_puts) NOTHING(seq_printf) NOTHING(seq_write) NOTHING(mangle_path) NOTHING(time64_to_tm)
NOTHING(access_process_vm) NOTHING(check_move_unevictable_folios) NOTHING(fd_install) NOTHING(put_unused_fd) NOTHING(fdget) NOTHING(fget)
NOTHING(get_task_mm) NOTHING(mmput) NOTHING(inode_set_bytes) NOTHING(iov_iter_advance) NOTHING(kmem_dump_obj) NOTHING(vmalloc_dump_obj)
NOTHING(mm_compute_batch) NOTHING(unpin_user_page) NOTHING(strnlen_user)
REFUSE(__mm_populate) REFUSE(alloc_file_pseudo) REFUSE(anon_inode_getfile) REFUSE(d_path) REFUSE(dentry_open) REFUSE(do_mmap)
REFUSE(dynamic_dname) REFUSE(file_path) REFUSE(get_unused_fd_flags) REFUSE(iov_iter_extract_pages) REFUSE(memory_read_from_buffer)
REFUSE(proc_dointvec) REFUSE(proc_dointvec_minmax) REFUSE(proc_doulongvec_minmax) REFUSE(shmem_read_folio_gfp)
REFUSE(shmem_read_mapping_page_gfp) REFUSE(vmf_insert_pfn_prot) NOTHING(init_pseudo)
