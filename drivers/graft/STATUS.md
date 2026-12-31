# What the translator really does

Claudio's rule: every word the translator knows is either **real**, **enough** (does less than Linux, on purpose, and
here is why that's fine) or **nods** (says "fine" and does nothing). Update this list with every new driver.
Last checked: December 31, 2026, with `e100`.

"Seen" means it ran in the virtual machine during a test that would have failed without it. "Read" means the code is there
but no test has forced it to run.

| Words | State | Checked | Notes |
|---|---|---|---|
| `kmalloc` family, `kfree` | real | seen | Always from memory that is never paged out. Always zeroed. `GFP_` flags ignored |
| `ioread`/`iowrite`, `pci_iomap` | real | seen (memory) | Port access is written but no card used it |
| `pci_enable_device`, `pci_set_master`, config words | real | seen | |
| `pci_request_regions` | nods | | NT hands a card to one driver only |
| `pci_*` power, wake, `device_set_wakeup_enable` | **nods** | | Sleep isn't supported. Must become real for laptops |
| `request_irq`, `free_irq` | real | seen | One interrupt per card, no MSI. The Linux handler runs in the real interrupt |
| `dma_alloc_coherent`, `dma_pool_*` | enough | seen | Contiguous, below 4 GB, whole pages per block |
| `dma_map_single` | enough | seen | Packets only. Anything else is refused loudly, not faked |
| `dma_sync_*`, `dma_unmap_*` | nods | | True on x86 without an IOMMU: there is nothing to do |
| `spin_lock`, `_irqsave`, `_irq`, `_bh` | real | seen (one core) | Several cores: read only. 64-bit ReactOS uses one core today |
| `spin_lock_irqsave` flags | enough | seen | Kept in 32 bits, which is all that matters |
| `mb`, `rmb`, `wmb`, `dma_rmb` | real | read | |
| `timer_setup`, `mod_timer`, `del_timer_sync` | real | seen | Steps of about 10 to 16 ms, though `HZ` says 1 ms |
| `schedule_work`, `cancel_work_sync` | real | **read** | Only `e100`'s "card is stuck" path uses it |
| `napi_*` | real | seen | One DPC per card |
| `netif_*_queue`, `ndo_tx_timeout` | real | queue seen, timeout **read** | No test has made a card hang yet |
| `sk_buff` | enough | seen | One flat buffer of up to 1984 bytes. No fragments, no clones, no jumbo frames |
| `netif_receive_skb`, `eth_type_trans` | enough | seen | `eth_type_trans` returns the type but doesn't sort packets by address |
| `register_netdev`, `alloc_etherdev`, `rtnl_lock` | enough | seen | One network device per card |
| `netif_carrier_on/off` | real | seen | Tells NT "cable in" and "cable out" |
| Multicast list, promiscuous mode | real | read | Set by NT at start, not tested by itself |
| `ethtool_ops` | enough | seen | Link speed and the self-test are used, the rest is reachable but nobody asks |
| `request_firmware` | says no | seen | Always "not found", which drivers must handle. Two card versions refuse to start |
| `printk`, `%pM`, `%ph` | real | seen | Loud and quiet messages look the same |
| `system_state`, suspend, resume, PCI error recovery | **nods** | | Never called |
| `skb_tx_timestamp`, `ethtool_op_get_ts_info` | nods | | Nobody asks for time stamps |

## Tests so far

All in QEMU without hardware acceleration, one processor core, on ReactOS's ready-made 64-bit system
0.4.17-dev-1613 with our `lxe100.sys` added. Never on a real computer.

- Before: `ipconfig` shows no network card. After: address by DHCP, ping 4 of 4.
- `tests/nettest.c` (with `tests/echo.py` on the other end) sends random-looking data to an echo server and compares every byte that comes back.
  Passed on 82559ER (31 MB each way), 82557B, 82801 and 82550.
- 82551 (revision 15) refuses to start because of its firmware file, cleans up, and the system carries on.
- `GRAFT_SELFTEST`: probe, open, stop, open, stop, remove, ten times over, on 82559ER and 82801.
  Then 20 MB each way, all correct.
- Linux's own card test: link, EEPROM and chip self-test pass. Both loopback tests fail. QEMU's version of the card doesn't
  imitate loopback, so that needs a real card.

## Open questions

- Switching a network card off while the system runs (`DIF_PROPERTYCHANGE`) is refused. ReactOS's own `e1000` card
  is refused the same way, so that isn't the graft. It means NT itself has never called our `MiniportHalt`.
- PawOS built whole with GCC, graft included, builds without errors but stops early while starting
  (`Assertion failed: Heap != NULL`, `sdk/lib/rtl/heap.c`), before `lxe100.sys` loads.

## Next, on the way to AMD graphics

1. **Size of `long`.** AMD's driver writes `unsigned long` about a thousand times, in almost 200 files, and means 64
   bits. The plan to try: compile the Linux side with a Linux compiler, so `long` keeps its size, convert the object files, and let only
   the functions in `host.h` speak the Windows calling convention.
2. **One shared layer** instead of a copy inside every `.sys`.
3. **Next patient: `bochs`**, Linux's 737-line driver for QEMU's own graphics card. It uses the same graphics core (DRM)
   and the same memory manager (TTM) as AMD's driver, and it can be tested without a real card.
