// SPDX-License-Identifier: GPL-2.0-only
/* Words that Intel's drivers mention but that nobody should ever use here, as in ../../missing.c: using one writes "MISSING WORD" to the log. */
void graft_missing(const char *name);
#define NOTHING(n) long n(void) { graft_missing(#n); return 0; }
#define REFUSE(n)  long n(void) { graft_missing(#n); return -38; }

/* Files for people who debug the driver */
REFUSE(simple_attr_open) REFUSE(simple_attr_read) REFUSE(simple_attr_release) REFUSE(simple_attr_write)
REFUSE(single_open) REFUSE(single_open_size) REFUSE(single_release) REFUSE(seq_read) REFUSE(seq_lseek) REFUSE(generic_file_llseek)
NOTHING(relay_open) NOTHING(relay_close) NOTHING(relay_flush) NOTHING(relay_buf_full) NOTHING(relay_switch_subbuf)
/* Graphics chips from before 2010, and tablets */
NOTHING(intel_gmch_enable_gtt) NOTHING(intel_gmch_gtt_clear_range) NOTHING(intel_gmch_gtt_flush) NOTHING(intel_gmch_gtt_get) NOTHING(intel_gmch_gtt_insert_page)
NOTHING(intel_gmch_gtt_insert_sg_entries) NOTHING(intel_gmch_gtt_read_entry) NOTHING(intel_gmch_probe) NOTHING(intel_gmch_remove)
REFUSE(pci_bus_alloc_resource) REFUSE(release_resource) NOTHING(pcibios_align_resource)
NOTHING(iosf_mbi_punit_acquire) NOTHING(iosf_mbi_punit_release) NOTHING(iosf_mbi_assert_punit_acquired)
NOTHING(iosf_mbi_register_pmic_bus_access_notifier) NOTHING(iosf_mbi_unregister_pmic_bus_access_notifier_unlocked) NOTHING(on_each_cpu_cond_mask) NOTHING(__cpu_online_mask)
/* Memory that goes to the disk, and an old way for programs to see it */
NOTHING(folio_redirty_for_writepage) REFUSE(kernel_write) NOTHING(writeback_iter) NOTHING(find_vma)
