# How big is AMD's driver for the graft?

Counted on 2026-12-31 with Linux 6.12.124's `amdgpu`, unchanged, against the translator in `kernel/`. Nothing of it runs yet, and
none of its files are in this repository. The count is repeatable: Linux's own build lists the files and their folders
(`make -n`), our settings and stand-ins from `kernel/include` go in front.

| | |
|---|---|
| Driver files that build | **778 of 778** (768,000 lines, plus their headers) |
| Size of the result | about 9 MB, and `tools/elf2coff.py` converts it |
| Words the translator lacks | **104** (the QEMU card's driver needed 278 when we started from zero) |
| Words it would use that only complain so far | 4, all for ordinary programs opening the card |

Left out by the settings used: ACPI (laptop parts), sound over HDMI, compute without graphics (KFD), very old cards (SI and CIK).

"Builds" is a small word. It means every name and type fits. It doesn't mean the answers are good enough for a real card.

## The 104 words

| Subject | How many | Words |
|---|---|---|
| The PCI slot: settings, sleep, speed, card BIOS | 38 | `page_is_ram`, `pci_alloc_irq_vectors`, `pci_assign_unassigned_bus_resources`, `pci_bus_resource_n`, `pci_clear_master`, `pci_dev_put`, `pci_device_is_present`, `pci_enable_atomic_ops_to_root`, `pci_find_ext_capability`, `pci_free_irq_vectors`, `pci_get_class`, `pci_get_domain_bus_and_slot`, `pci_ignore_hotplug`, `pci_irq_vector`, `pci_load_saved_state`, `pci_map_rom`, `pci_read_config_dword`, `pci_read_config_word`, `pci_rebar_get_possible_sizes`, `pci_release_resource`, `pci_reset_function`, `pci_resize_resource`, `pci_restore_msi_state`, `pci_restore_state`, `pci_save_state`, `pci_set_master`, `pci_set_power_state`, `pci_store_saved_state`, `pci_unmap_rom`, `pci_wait_for_pending_transaction`, `pci_wake_from_d3`, `pci_write_config_dword`, `pci_write_config_word`, `pcie_bandwidth_available`, `pcie_capability_read_word`, `pcie_get_mps`, `pcie_get_speed_cap`, `pcie_get_width_cap` |
| Interrupts | 10 | `disable_irq`, `enable_irq`, `free_irq`, `generic_handle_domain_irq`, `handle_simple_irq`, `irq_create_mapping_affinity`, `irq_domain_instantiate`, `irq_domain_remove`, `irq_set_chip_and_handler_name`, `request_threaded_irq` |
| Exact timers and clocks | 8 | `hrtimer_cancel`, `hrtimer_forward`, `hrtimer_init`, `hrtimer_start_range_ns`, `hrtimer_try_to_cancel`, `jiffies_to_usecs`, `ktime_get_mono_fast_ns`, `ktime_get_raw` |
| Firmware files | 4 | `firmware_request_nowarn`, `release_firmware`, `request_firmware`, `request_firmware_direct` |
| Memory the card reads and writes | 6 | `__kmalloc_large_noprof`, `dma_addressing_limited`, `dma_map_resource`, `dma_set_coherent_mask`, `dma_set_mask`, `dma_unmap_resource` |
| Screen brightness, temperature, power, performance counters | 12 | `backlight_device_register`, `backlight_device_unregister`, `devm_backlight_device_register`, `devm_of_find_backlight`, `emergency_restart`, `hwmon_device_register_with_groups`, `hwmon_device_unregister`, `orderly_poweroff`, `perf_event_update_userpage`, `perf_pmu_register`, `perf_pmu_unregister`, `power_supply_is_system_supplied` |
| Screen data cable (I2C) | 3 | `i2c_add_adapter`, `i2c_add_numbered_adapter`, `i2c_del_adapter` |
| Threads | 5 | `__get_task_comm`, `kthread_create_on_node`, `kthread_should_stop`, `kthread_stop`, `yield` |
| Devices and odds and ends | 18 | `__num_cores_per_package`, `__printk_ratelimit`, `_dev_emerg`, `add_taint`, `cpu_info`, `default_llseek`, `device_create_file`, `device_link_add`, `device_link_del`, `device_remove_file`, `devm_device_add_group`, `param_ops_bint`, `param_ops_hexint`, `param_ops_ullong`, `platform_device_register_full`, `platform_device_unregister`, `seq_putc`, `system_state` |

## The real mountain: words that exist but aren't good enough yet

1. **Picture memory types** (`set_pages_*`): only nod today. A real card would read stale data.
2. **Several processor cores**: read only, never run. Any PC with an AMD card has them.
3. **Memory**: AMD wants gigabytes in pieces, gets 2 MB blocks that are never handed back.
4. **Our screen glue** (`kernel/drm.c`) only knows simple cards whose memory is one flat window.
5. **Programs opening the card** (`ioctl`, `mmap`, file handles): not there. Without them no 3D, because Mesa, the open 3D library, needs
   them, and Mesa has to be brought over too.
6. **Sleep, power and fan control** on real hardware.

## What can be tested without an AMD card

- Each of the 104 words, with the drivers that already run and a few more for QEMU's devices.
- Loading AMD's driver in a virtual machine: it starts, looks for a card, finds none and has to leave cleanly.
- AMD's screen timing mathematics (floating point in the kernel): same input here and on Linux must give the same output.
- The whole road for 3D, with `virtio-gpu`, Linux's driver for a virtual 3D card in QEMU, and Mesa.

QEMU has no imitation of any card `amdgpu` drives. Waking up a card, its firmware, its screens and its speed need a real one,
in a spare PC.

## Firmware: what the licence says

`amdgpu` names 567 firmware files. AMD's licence (read in Debian's copyright file for firmware-nonfree, 2025-08-08; the original in
linux-firmware couldn't be reached from here) lets anyone copy and pass them on, free of charge, in binary form, if AMD's
copyright, permission and disclaimer texts come along. It forbids taking them apart and points to US export law. It isn't
an open licence, so the files don't belong among this repository's GPL sources. Linux distributions ship them as a
separate package. This is a reading by a programmer's assistant, not legal advice. **No firmware is in this repository.**
