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

## The new translator (`kernel/`), word by word

"Seen" means it ran while the graphics driver was tested.

| Words | How real | Tested | Notes |
|---|---|---|---|
| `current`, `schedule`, `wake_up_process` | real | seen | Every NT thread that comes by gets a Linux task. Entries are kept for good |
| Mutexes, `ww_mutex`, semaphores, wait queues, completions | real | seen | Linux's own code on top of the line above |
| Spinlocks, `irqsave`, read/write locks | real | seen (one core) | Several cores: read only |
| `preempt_disable` alone | **nods** | | Fine on one core. On several, NT may move the thread |
| Work queues, delayed work | enough | seen | 1 to 4 NT threads per queue. Priorities are ignored |
| Timers | real | read | One sorted list and one NT timer |
| Kernel threads, `kthread_worker` | enough | read | Can't be stopped from outside yet |
| RCU, SRCU | real | seen | Simple and slow. All SRCU users share one waiting room |
| `kmalloc`, `vmalloc`, caches | real | seen | All from NT's nonpaged pool. Freeing twice stops the system on purpose |
| `alloc_pages`, `struct page` | real | seen | 2 MB blocks from NT, given out in pieces, never handed back. No piece above 2 MB |
| `ioremap`, write-combining | real | seen | |
| `vmap` | real | read | |
| `set_pages_wc` and family | **nods** | | QEMU doesn't care. **Must be real before an AMD card** |
| Per-CPU data | real | seen | 64 KB of spare room per processor, never reused |
| DMA mapping | enough | read | Address in memory = address for the card, no IOMMU |
| Devices, classes, `devm_*` | enough | seen | No sysfs, nobody is told about new devices |
| PCI | enough | seen | NT finds and switches on the card. No config space, no interrupts, no MSI yet |
| Files, inodes, `shmem` | enough | seen | Just enough to exist. Swappable buffers have no memory behind them yet |
| Random numbers | **weak** | seen | Fine for hash keys, not for secrets |
| `copy_from_user`, `mmap`, file handles | **not there** | | No ordinary program can open the card yet. 3D needs this |
| 45 more words | say so in the log | | `kernel/missing.c` |

## Tests so far

### Network (`lxe100`)

All in QEMU without hardware acceleration, one processor core. Most ran on ReactOS's ready-made 64-bit system
0.4.17-dev-1613 with our `lxe100.sys` added. Never on a real computer.

- PawOS built whole by us (GCC 8.4, graft included): starts, gets online, ping 4 of 4, 10 MB each way correct.

- Before: `ipconfig` shows no network card. After: address by DHCP, ping 4 of 4.
- `tests/nettest.c` (with `tests/echo.py` on the other end) sends random-looking data to an echo server and compares every byte that comes back.
  Passed on 82559ER (31 MB each way), 82557B, 82801 and 82550.
- 82551 (revision 15) refuses to start because of its firmware file, cleans up, and the system carries on.
- `GRAFT_SELFTEST`: probe, open, stop, open, stop, remove, ten times over, on 82559ER and 82801.
  Then 20 MB each way, all correct.
- Built the two-compiler way (64-bit `long`), 82559ER on ReactOS's system: 20 starts and stops, ping 3 of 3, 10 MB each way correct.
  The other card versions and our own whole build were tested before that change, not after.
- Linux's own card test: link, EEPROM and chip self-test pass. Both loopback tests fail. QEMU's version of the card doesn't
  imitate loopback, so that needs a real card.

### Graphics (`lxbochs`)

- ReactOS's system with our driver in place of its own: starts, and the whole desktop runs on Linux's driver.
  At 800x600 the icons, start button and background are the same, pixel for pixel, as with ReactOS's own driver.
- `tests/setmode.c`: all 13 sizes from 640x480 to 1920x1080, three rounds, 40 squares drawn and read back in each. 39 changes, 0 bad.
- Then four more rounds while `nettest` ran on the grafted network driver: 10 MB each way, all correct.
- PawOS built whole by us with `GRAFT_BOCHS=ON`: starts on both grafted drivers, 26 size changes with 0 bad, then 10 MB each way correct.
- Found on the way: the card's 16 MB hold only one full-HD picture. So all sizes now share one piece of picture memory.
- After many quick size changes ReactOS's taskbar can end up in the wrong place or vanish. The same test with ReactOS's own driver
  does that too, so it isn't the graft. That run also had 2 of 38 changes with one wrong square, probably a window repainting over
  the square between drawing and reading. So one stray square from this test means "run it again", not "broken driver".
- Never on a real PC, never on several cores.

## Open questions

- Switching a network card off while the system runs (`DIF_PROPERTYCHANGE`) is refused. ReactOS's own `e1000` card
  is refused the same way, so that isn't the graft. It means NT itself has never called our `MiniportHalt`.

## Next, on the way to AMD graphics

AMD's driver has been built against the new translator, all of it. What is missing, what is too weak and what the firmware's licence
says: [amd-count.md](amd-count.md).

1. **Interrupts, MSI and PCI settings** for the new translator, then move the network driver onto it.
2. **The rest of the 104 words**, then load AMD's driver without a card.
3. **Several cores** and real picture memory types.
4. **Programs opening the card**, tried with `virtio-gpu` and Mesa.
5. A spare PC with an AMD card, when Fett decides it's time.
