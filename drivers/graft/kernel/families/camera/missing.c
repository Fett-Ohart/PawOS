// SPDX-License-Identifier: GPL-2.0-only
/* As kernel/missing.c: using one writes "MISSING WORD" to the log */
void graft_missing(const char *name);
#define NOTHING(n) long n(void) { graft_missing(#n); return 0; }
#define REFUSE(n)  long n(void) { graft_missing(#n); return -38; }
#define QUIET(n)   long n(void) { return 0; }  /* asked for every time, and rightly nothing to do */

/* Pictures in a program's own memory, or shared with a graphics card */
REFUSE(frame_vector_create) NOTHING(frame_vector_destroy) REFUSE(frame_vector_to_pages) NOTHING(frame_vector_to_pfns) REFUSE(get_vaddr_frames) NOTHING(put_vaddr_frames)
REFUSE(remap_vmalloc_range) NOTHING(vm_map_ram) NOTHING(vm_unmap_ram) NOTHING(set_page_dirty_lock) NOTHING(__vma_start_write)
REFUSE(dma_buf_export) REFUSE(dma_buf_fd) REFUSE(dma_buf_get) NOTHING(dma_buf_put) REFUSE(dma_buf_vmap_unlocked) NOTHING(dma_buf_vunmap_unlocked)
/* Statistics as files */
QUIET(uvc_debugfs_init) QUIET(uvc_debugfs_cleanup) QUIET(uvc_debugfs_init_stream) QUIET(uvc_debugfs_cleanup_stream)
/* Cameras made of several chips */
QUIET(v4l2_ctrl_add_handler) NOTHING(v4l2_ctrl_merge) NOTHING(v4l2_ctrl_replace)
char v4l2_subdev_call_wrappers[256], v4l2_subdev_fops[512]; /* only their addresses are taken */
