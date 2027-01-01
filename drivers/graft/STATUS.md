# What the translator really does

The rule: every word the translator knows is either **real**, **enough** (does less than Linux, on purpose, and
here is why that's fine) or **nods** (says "fine" and does nothing). Update this list with every new driver.
Last checked: December 31, 2026, with Linux 7.4.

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

"Seen" means it ran while the graphics driver or the practice card (`edu/`) was tested.

| Words | How real | Tested | Notes |
|---|---|---|---|
| `current`, `schedule`, `wake_up_process` | real | seen | Every NT thread that comes by gets a Linux task. Entries are kept for good |
| Mutexes, `ww_mutex`, semaphores, wait queues, completions | real | seen | Linux's own code on top of the line above |
| Spinlocks, `irqsave`, read/write locks | real | seen (one core) | Several cores: read only |
| `preempt_disable` alone | real | seen (one core) | Raises to DISPATCH_LEVEL |
| `irq_work` | real | seen | A DPC |
| Calculating with fractions (`kernel_fpu_begin`) | real | seen | Saves and restores the registers, no switching in between. AMD's formulas haven't run yet |
| Work queues, delayed work, switching work off | enough | seen | 1 to 4 NT threads per queue. Priorities are ignored |
| Timers, exact timers (`hrtimer`) | enough | seen | Sorted lists and one NT timer. A driver's first exact timer turns the PC's clock to 1 ms: 0.8 to 0.9 ms late on average, 2.0 at worst |
| Kernel threads, `kthread_stop`, `kthread_worker` | enough | read | |
| RCU, SRCU | real | seen | Simple and slow. All SRCU users share one waiting room |
| `kmalloc`, caches | real | seen | Cut from real pages, so a card can be told where they are. Freeing twice stops the system on purpose |
| `vmalloc` | real | seen | Single pages seen through a window, like on Linux. `vmalloc_to_page` works |
| Buses that Linux code brings itself (`bus_register`, `driver_register`) | real | seen | For virtio, whose card holds a device that a second driver takes, and for USB |
| `alloc_pages`, `struct page` | real | seen | 2 MB blocks from NT, given out in pieces, handed back when the driver leaves. No piece above 2 MB |
| `ioremap`, write-combining | real | seen | |
| `vmap` | real | read | |
| `set_pages_wc` and family | real | | Changes the page tables, on every processor, and empties the caches. QEMU doesn't care about the kind of memory, so only the page tables were checked, not a real cache |
| Per-CPU data | real | seen | 64 KB of spare room per processor, never reused |
| DMA mapping | enough | seen | Address in memory = address for the card, no IOMMU |
| Devices, classes, `devm_*` | enough | seen | No sysfs, nobody is told about new devices |
| PCI settings, finding cards and bridges, saving and restoring | real | seen | The far settings (beyond 256 bytes) and everything PCI Express: read |
| PCI reset, speed, card BIOS | real | read | Reset only the modern way (FLR) |
| Bigger windows onto a card (resizable BAR) | says no | | NT has already given out the addresses |
| Interrupts, threaded ones, `disable_irq` | real | seen | The card is muted in the interrupt, Linux's handlers run in a DPC. Messages (MSI) when PawOS can, the wire otherwise. One interrupt per card, no MSI-X |
| Interrupts inside a card (`irq_domain`) | real | seen | |
| ACPI | one table | seen | Off for Linux, PawOS runs it. `kernel/acpi.c` looks up the video BIOS in table VFCT and hands it over in `pci_dev.rom` |
| Platform devices and drivers | real | seen | Meet by name (`kernel/bus.c`, `extras.c`) |
| Firmware files | real | seen | From `system32\drivers\firmware`. Only the list of countries and channels comes with PawOS |
| I2C (the screen's data cable) | real | read | |
| Brightness, temperature, `device_create_file` | enough | read | They exist for the driver, but PawOS doesn't look at them yet |
| `power_supply_is_system_supplied` | **nods** | | Always says "plugged in" |
| Performance counters | says no | | |
| Leaving (`kpi_end`) | real | seen | Exit functions, threads, timers, memory, in that order. Says in the log what a driver forgot |
| Files, inodes, `shmem`, small file systems (`init_pseudo`) | enough | seen | Just enough to exist. Pages of swappable buffers stay in memory |
| Random numbers | real | seen | Linux's own ChaCha20, fed by the processor's random numbers and by timing. `lxedu` compares it with the known answers |
| `copy_from_user`, `copy_to_user` | real | seen | For a program's own addresses only, checked by NT. Bad ones give `-EFAULT` |
| Opening the card, `ioctl` | real | seen | [The door](README.md#how-a-program-talks-to-the-card). Linux's own `drm_open`, `drm_ioctl`, `drm_release` run |
| `mmap` | enough | seen, card memory (TTM) too | All pages at once. Memory that could move is held in place while a program sees it |
| `capable()` | says yes | | On the render node only a context's priority hangs on it. The card node is cut down before Linux sees the question |
| File descriptors for sharing memory and fences (PRIME, `syncobj`, `sync_file`) | real | seen | They are ordinary NT handles, so `DuplicateHandle` and `CloseHandle` work. No `eventfd` yet |
| 32-bit programs | real | seen | Linux's calls look the same in 32 bits, except three that `door.c` translates (the third is i915's GETPARAM) |
| More words | say so in the log | | `kernel/missing.c` |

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

### On Linux 7.4 (December 31, 2026)

All in QEMU on ReactOS's ready-made system, one core. Our own whole PawOS build and `GRAFT_SELFTEST` have not been repeated on 7.4.

- `lxe100`: link, address, 5 MB each way all correct. Other card versions: not repeated.
- `lxbochs`: the desktop, and 95 size changes over 19 sizes with 0 bad. `setmode` now draws in a window of its own on top. Before that change
  1 or 2 of 38 had one wrong square, which was the desktop painting over it, as suspected.
- `lxedu`, the practice card: 46 checks right, 0 wrong, two rounds of start and stop, one processor. 200 interrupts with their threaded half,
  muting, the card reading and writing memory by itself, saved settings, inner interrupts, a firmware file, kinds of memory,
  and a crowd test: four helpers, a timer and RCU at the same locks and memory at once.
- `lxamdgpu`, AMD's whole driver: starts, finds no card, leaves, five times in a row. Shown QEMU's imitation of a Radeon from 2000, it says
  "not mine" (-19), which is right: Linux has another driver for those.

Three mistakes of ours came to light on the way:

- Helper threads used a task that no longer belonged to them. They looked for work now and then instead of being woken, and could fall asleep for good.
  6.12 had that too, it just hadn't bitten yet.
- `kmalloc` memory had no `struct page`, so mapping it for a card crashed.
- A stopped driver wasn't let go by NT, because it had no device object.

## USB (December 31, 2026)

Family `usb`: Linux's whole USB core, unchanged, on a pretend controller (`kernel/families/usb/bridge.c`) with two hubs, USB 2 and USB 3, eight ports each.
PawOS's own USB driver finds the gadget, gives it its address and moves the bytes (`usb/usb_glue.c`). Linux reads the descriptors and picks its driver.

| Part | How real | Tested | Notes |
|---|---|---|---|
| Finding a gadget, reading descriptors, choosing a configuration | real | seen | The address and the wake-up times (SET_SEL) are PawOS's business, Linux gets a nod |
| Control and interrupt transfers, in and out | real | seen | Buttons, sticks, rumble |
| Bulk transfers | real | seen | In from a pretend webcam; out and the closing packet of length zero only read |
| Isochronous transfers (webcams, sound) | real | seen, in only | Up to 1024 packets each; full 720p pictures, none lost |
| `usb_set_interface` | real | seen | |
| `usb_clear_halt`, `usb_reset_device` | real | **read** | |
| One function of a gadget with several (`&MI_00`) | real | seen | Linux sees only that function; the rest stays with PawOS's own drivers |
| USB 3 streams | says no | | |
| Unplugging, driver leaves, comes back | real | seen | Nothing left behind |
| Sleep | nods | | Autosuspend is off |

Seen in QEMU with PawOS's new USB driver (`usbxhci` + `usbhub3`), a pretend Xbox 360 and a pretend Xbox One pad, and Linux's `xpad` as `lxxpad.sys`:
2 cores, plugged and pulled out four times; 1 and 4 cores, both pads at once. Not tested: the old USB driver, fast (USB 2 high speed) and USB 3 gadgets, real ones.

Two things were missing in the common part: `device_is_registered()` always said no, so USB drivers never heard that their gadget was gone; and a
driver on a bus may now bring devices of its own on the same bus.

## Cameras (December 31, 2026)

Families `camera usb`, driver `lxuvc`: Linux's `uvcvideo`, unchanged, for the 84 webcams that Linux's own list says need special handling. All other
standard webcams use `drivers/usb/pawcam`, which also has the door, the question card and the camera sign for both (`door.c`, `stream.c`).

| Part | How real | Tested | Notes |
|---|---|---|---|
| Linux's camera nodes, picture queue and list of settings | real | seen | |
| Opening `/dev/videoN` and its ioctls | enough | seen | `camera.c` plays the one program that opens it; `video_ioctl2` is our own small one with only what `uvcvideo` answers |
| Steady (isochronous) and bulk pictures, YUY2 and MJPEG | real | seen | 320x240 to 1280x720 at 15 and 30 pictures a second |
| Unplugging idle and mid-picture, driver leaves and comes back | real | seen | One or two 24-byte pieces are left each time and cleaned up |
| Reading brightness and the like | real | seen | Setting them: **read** |
| Buttons on the camera, its metadata, pictures shared with a graphics card | refused | | |

Seen in QEMU with a pretend webcam that carries the numbers of two cameras from the list (isochronous and bulk), 4 cores and 1 core, 64-bit and 32-bit
programs, DirectShow and Media Foundation, and next to a second webcam on `pawcam`. On 1 core, emulated and overloaded, the steady stream lost
about one picture in ten at worst, and once gave several run together as one. **Not tested:** any real camera, so none of the special handling itself; the
camera's microphone; the old USB driver. Webcams from before the standard need Linux's `gspca`, which isn't here.

## Bluetooth (December 31, 2026)

Family `bt`: Linux's `net/bluetooth` and `btusb` with its Intel, Realtek, MediaTek and Broadcom parts, unchanged. Above it PawOS's own service (`base/services/bthserv`)
does what Linux's `bluetoothd` does: keys, coming back, headphones, buttons. Keyboards, mice and pads go to `drivers/hid/pawhid`. The window is `dll/cpl/bthprops`.

Seen in QEMU with a pretend USB adapter (`tests/btstick.py`) and pretend gadgets (`tests/btworld.py`, which needs Google's Bumble). "1, 4" are cores:

| What | Cores | Notes |
|---|---|---|
| Keyboards and mice, classic and Low Energy | 1, 4 | adapter on a serial port |
| Headphones, and the sound going back to the speakers | 1, 4 | SBC only |
| Eight buttons on headphones | 1, 4 | |
| Find, pair, services, sockets for programs (`tests/btprog.c`) | 1, 4 | 64-bit; USB 1 and USB 3 |
| Pulling the adapter out while music plays, four times | 1, 4 | USB 1 and USB 3 |
| A Realtek RTL8821C that wants its firmware | 4 | every byte arrived as in the file |
| A Realtek RTL8822C (13d3:3548, the one in Crackio), firmware and a call in 16 kHz (mSBC) | 4 | |
| Microphone of a headset (`tests/btrec.c`), sound both ways, the music back afterwards | 1, 4 | 8 kHz (CVSD); USB 3 only |
| Pulling the adapter out during a call and putting it back | 4 | the recording goes on |
| A headset that dials the PC by itself, also while the PC dials it | 4 | |

Not tested: any real adapter or gadget, an installed PawOS, 32-bit programs. The numbers question while pairing and "Forget" were never clicked in the window.

Microphones work only on USB 3 controllers: PawOS's driver for USB 1 controllers (uhci) can't do the steady kind of transfer (isochronous) that voice needs, USB 2 wasn't tried.
Earpieces for one ear that know only calls, no music, don't show up as sound devices.

Missing: better sound formats than SBC, Low Energy functions for programs (GATT), files from a phone, sleep. On a PC without any sound card,
older programs (waveOut) don't see the headphones.

- Firmware isn't in the repository. Without its file a chip that needs one stays off.
- If the driver didn't get through its start twice in a row, it stays off: `Unfinished` in its service key. Set that to 0 to try again.
- Voice in a stream to a gadget that gets behind: Windows' way (`USBD_START_ISO_TRANSFER_ASAP`) drops the pieces whose moment has passed, Linux's drivers expect them later.
  `StartsLate()` in `usb/usb_glue.c` names the moment then. Without it headsets heard small gaps on one core.
- A Realtek chip whose firmware file has nothing for its ROM version stays off without a word (`-ENODATA` in btrtl.c).
- A transfer refused while it is being sent must report back a tick later (`refuse()` in `families/usb/bridge.c`). Reporting at once let btusb send again without end
  after the adapter was pulled out.

## Several processors (December 31, 2026)

PawOS's own multi-core build (branch `claude/project-thread-vk0zva`, commit bd0230cf9) in QEMU without KVM, 2 and 4 processors:

- `lxedu`: 46 right, 0 wrong, two rounds on each. In the crowd test every processor took part.
- `lxbochs`: the desktop, and 95 size changes on each, 0 bad. `setmode` now tells apart "drawn wrong" and "covered by the taskbar": PawOS sometimes
  puts the taskbar above a window that is on top.
- `lxamdgpu`: five starts and stops on 4 processors. No card.
- `lxe100`: the system froze within a few 5 MB rounds. Not the graft: `tcpip.sys` took two locks in opposite order (fixed in this branch, "One lock for
  datagrams being put together"). After that 20 rounds of 5 MB each way on 4 processors, all correct, and pings of 9000 bytes.
- Not tried: more than 4 processors, KVM, a real PC, stopping the network driver while others use it.

## The door for programs (December 31, 2026)

`tests/door.c`, on the multi-core build in QEMU, 1 and 4 processors, with `lxvgem` (Linux's driver without a card) and with `lxbochs` while it drew
the desktop, also both at once as `PawCard0` and `PawCard1`. 0 wrong in every run, 5,000 to 30,000 checks each:

- The driver says its name, and refuses what it should: calls for the screen's master, unknown calls, no address, addresses with nothing there, in the
  kernel, read-only or wrapping around, also when hidden inside a structure.
- Picture memory: starts empty, two views show the same, a view keeps memory alive after it was given back, no view of somebody else's memory or past
  the end, 128 MB in one piece.
- 12 programs that leave and 6 that are killed with 8 MB in view each: all of it comes back.
- 8 threads on one handle for 5 to 20 seconds. Afterwards the driver leaves and starts again, and all 19 screen sizes still work.

Not tried: the card's own memory (`lxbochs` keeps programs' pictures in the PC's memory), so `ttm_bo_pin` and write combining for programs have only
been read. AMD's driver without a card has no door, so its own questions haven't been asked either.

Found on the way: buses had no `sysdata`, so `pci_domain_nr` crashed. AMD's driver asks that too. And `_SEH2_TRY` only catches anything when
`${PSEH_LIB}` is linked to the very target that compiles it. Without it there is no warning, the catch is just missing.

## 3D (December 31, 2026)

`lxvirtio`, Linux's own virtio-gpu driver (18 files, unchanged), with QEMU 8.2's `virtio-gpu-gl-pci`. It hands 3D work to the computer QEMU runs on. There,
in our container, Mesa draws it with the processor, so the speed says nothing about a real card.

- [`tests/draw.c`](tests/draw.c) turns a cube through the door: memory for points, picture and depth, two shaders, 3 calls and a wait for each picture. The background is
  the colour we asked for, the cube has the right size, and the same scene gives the same picture bit for bit.
- 1 processor: 301 pictures, about 100 a second. 4 processors: three programs at once, 1,501 pictures each, 139 a second in the one we watched; 262 when alone.
- `tests/door.c` on it: 37,560 right, 0 wrong on 4 processors. Four starts and stops, drawing again afterwards.
- Everything older again: `lxedu` 46 right, `lxamdgpu` 3 starts, `lxvgem`, `lxbochs` with 19 sizes, on 1 and 4 processors.

What it brought to light, both would have hit AMD's driver:

- **Counting bits** (`hweight32`): Linux calls it from inside assembler and trusts it to leave every other register alone. The C version we used
  didn't, so now and then a neighbouring value was lost.
- Cards had no `dma_parms`, so drivers couldn't say how big a piece they take.

Not tried: Mesa, blobs (memory of the host seen by a program), sharing between programs. QEMU 8.2 has no Vulkan (venus) for this card.
How to start QEMU for it: `-vga none -device virtio-gpu-gl-pci -device VGA -display sdl,gl=on`, in that order, or QEMU stops with "Couldn't find current GLX
or EGL context". Changing the CD a second time crashed `cdfs.sys` (80000016).

## Before a first real chip (December 31, 2026)

QEMU only, one core unless it says otherwise. "New disc" is PawOS-2026-12-31c (branch `claude/pawos-clean`).

| | What was seen |
|---|---|
| Log on a disk | FAT32 on an IDE drive, new disc. `lxfreeze` prints four lines, two of them where writing isn't possible, then switches interrupts off for good. All four were in the file afterwards |
| Restart timer | The frozen machine restarted by itself. After a Y it still ran 85 seconds later, timer off. Only Linux's `i6300esb` was seen; `sp5100_tco`, the one for AMD mainboards, starts and says that there is no such chip |
| Video BIOS from ACPI | A table VFCT with two images, one of another chip: the right one is found, every byte right, old and new disc. AMD's driver finds it through `pci_dev.rom` (read in its code, not seen) |
| Windows onto memory | One onto NT's own memory is refused, as in Linux. 256 MB, 512 MB, 1 GB: both ends right. **2 GB was refused: NT had room for 1.85 GB of windows in all.** `MiBuildSystemPteSpace` now adds as much room as there is memory, up to 16 GB more (0.2% of the memory). With that, 2 GB passes three times over. Without it AMD's driver should go on with small windows (read, not seen) |

Again after all this: `lxedu` 47 right on one and four cores (51 where the big window is there, plus one wrong on discs without our test firmware file),
`lxamdgpu` two starts and stops without a card on one and four cores, desktop on `lxbochs` with the door test 48,070 right, the cube 301 pictures, on four cores.

Not tested: a file system other than FAT32, a real countdown chip, reserved memory on a real PC. On our own older disc a stick plugged
in while running got no drive letter, and the machine once stopped in its USB driver; the new disc has newer USB code.
`KeBugCheck` and other stops of PawOS leave the countdown running, so they end in a restart too.

`new-linux.py words` lists the `watchdog_` words as missing: `watch/watch.c` has them, and it is only in `lxwatch`.

**The whole rehearsal from the USB stick** (PawOS-USB-2026-12-31, UEFI, USB 3, log on the stick itself): `careful lxedu`, Y, timer off; then `careful lxfreeze`,
solid freeze, restart by itself, back on the desktop about three minutes later. The video BIOS is found there too; the UEFI loader writes down the ACPI list
behind 256 PCI buses and in another place, so the search had to learn that. All on four cores, the log also on one.

**Messages instead of a wire (MSI).** On a real PC only ACPI knows which wire a card has, so cards now send their interrupt as a message when they can.
PawOS hands out the numbers (`HalAllocateMessageTarget` in its private table, the one its PCI bus driver should use too). `lxedu`: 200 of 200 came as messages, on the stick,
one and four cores, and again after each stop and start. Older discs without that table entry fall back to the wire and say so. All messages go to the first processor.
Not tested: several messages for one card (we take one), MSI-X, a real card.

**Emptying caches (2026-12-31).** The translator claimed a processor without `clflush`, so graphics drivers emptied every processor's whole cache instead of a
few lines, hundreds of times. They do that in DPCs too, and there `host_on_each_cpu` let go of the thread it had interrupted: a blue screen (1E) in
`KeRevertToUserAffinityThread`, 3 of 3 with a DirectX cube started in the background. Now `clflush` is claimed when the processor has it, and `host_empty_caches`
interrupts all processors instead of moving there. The same test then ran 30 seconds and left. Tried with `lxi915` and `lxxe`, start and stop 3 of 3 each.
Every other driver with this translator must be joined or built again to get it.

**Settings for a driver.** The registry value `Options` next to `LogFile` holds Linux's own module settings (`runpm=0 aspm=0`), set before the driver starts.
The log says for each one whether it was taken. `careful` takes them as its last word.

**Sharing between programs, 32-bit programs, the card's own memory.** `tests/share.c` passes pictures and fences from one program to another as handles;
`tests/door.c` has a check that asks for more than the card holds. Both as 64-bit and 32-bit programs, QEMU only:

| Driver | Cores | `share` | `door` |
|---|---|---|---|
| `lxvgem` | 1 and 4 | 82 right, 0 wrong | 0 wrong |
| `lxvirtio` (with `syncobj`) | 2 | 82 right, 0 wrong | not run |
| `lxqxl` (Linux's qxl, whole TTM) | 2 | 74 right, 0 wrong | 0 wrong (64-bit; 32-bit not finished) |
| `lxvram` (ours: pictures live in the card) | 4 | 74 right, 0 wrong | 0 wrong, 10,057 pictures made in the card, 18 in the PC because the card was full |

`qxl` keeps programs' pictures in the PC's memory, so it never proved that card memory works. That is why `vram/` exists: it moves each picture into the card
and falls back to the PC's memory when the card is full.

## Wi-Fi chips (December 31, 2026)

Intel, Realtek, MediaTek, Atheros, Qualcomm and Broadcom, cards and USB sticks: which drivers, which cards, what was seen and what wasn't is in [WIFI-CHIPS.md](WIFI-CHIPS.md). Built and loaded, no real chip yet.

## NVIDIA's open driver, Nouveau (December 31, 2026)

QEMU, disc PawOS-2026-12-31d, one and four processors, no real NVIDIA card. Details: [nvidia-count.md](nvidia-count.md).

- `lxnouveau`: starts, finds no card, leaves, five times in a row on each. No missing word used, nothing left behind that `lxedu` doesn't leave too.
- Again afterwards, because shared files grew: `lxamdgpu` three starts and stops without a card, `lxedu` 46 right and 1 wrong (that disc lacks our test firmware file),
  each on one and four processors. The door test on `lxvgem`, four processors: 7,082 right, 1 wrong. The wrong one is the 128 MB picture, NT had no whole 2 MB block
  left in this machine with 1.5 GB. The older `lxvgem` fails the same way on the same disc, so it isn't new, but it hasn't been looked into. Built but not run again: `lxe100`, `lxvirtio`, `lxwatch`. `lxbochs` wasn't built.
- New words, for now only read: reading and writing locks with interrupts off, `schedule_hrtimeout`, `disable_work_sync`, `dma_alloc_pages`, `pci_enable_rom`,
  `pci_enable_msi`, `crc32_le`, sheaves (memory fetched beforehand), Linux's maple tree. `pci_set_power_state` says no.
- **On a pretend GTX 1650** made for QEMU (`tests/pretend`): starts completely, runs, leaves, 5 of 5 on one and on four processors. `tests/nvidia.c` 108 of 108. The card taken away
  at eight different moments: never a hang. NVIDIA's real firmware files load. Nothing was computed or drawn, the pretend card can't.
- Found that way, in parts every driver shares: a card's 64-bit windows weren't marked as such, text options (`param_ops_string`) did nothing, `usleep_range` of a few
  microseconds lasted a whole tick, and an option can now name its module (`nouveau.debug`). Afterwards, one and four processors: `lxamdgpu` 3 of 3, `lxedu` 46 right and the same 1 wrong,
  door test on `lxvgem` 11,000 right on one, 6,958 right and the same 1 wrong on four.
- After joining with the exact timers, the sharing between programs, the network family and the Intel thread's fix that lets every driver say goodbye (`module_exit`), one and four processors:
  Nouveau on the pretend card 3 of 3 each, `nvidia` 108 of 108 twice on each, card gone 2 of 2, `lxamdgpu` 3 of 3, `lxedu` 50 right and the same 1 wrong, `share` on `lxvgem` 82 right.
  `door` on `lxvgem`: all right on one processor; on four, 3 wrong, all because **NT had no whole 2 MB block left** (1.5 GB machine). That is a real limit: `kernel/mm.c` needs a way to live
  with smaller blocks. The network drivers were built, not run.
- Nouveau's settings are a family of their own now (`kernel/families/nvidia`), so the others no longer see them. Tested again afterwards, one and four processors: same results. And once more with the cache repair (8a4cbbc0) and monitors that come and go: the same. Since then also as on a laptop: behind a bridge, its BIOS from ACPI's `_ROM`, from the real USB stick (nvidia-count.md).
- **Orders and a monitor** (`work=on,screen=on`, January 1, 2027, UTC): work and copies 139 of 139, Vulkan and DirectX cubes run (black, it can't draw), and PawOS's desktop runs on
  `lxnouveauv` in full HD, one, two and four processors, cable out and in. All screen sizes twice, too, since a mistake in the kernel's stack growing is repaired. Only the older way without NVIDIA's GSP firmware. AMD's and Intel's drivers weren't joined again for this.
- NVIDIA's temperature, clock, load and power can be read, through a file of our own; only with a pretend firmware so far. The repair of `sysfs_emit` that came with it concerns every driver (nvidia-count.md).
- Trap: Nouveau's settings switch on `IOMMU_API`, which nobody here has. The common `settings.txt` switches it off for every family.

## Intel's drivers, xe and i915 (December 31, 2026)

QEMU, disc PawOS-2026-12-31d, one and four processors, no Intel graphics (QEMU has none). Details: [intel-count.md](intel-count.md).

- `lxxe` and `lxi915`: start, find no card, leave, five times in a row each, on one and on four processors.
- `lxi915` on our pretend Intel chip: finds the screen, shows a picture, its engines do their start-up work; five starts and stops, four processors.
- **Found on the way, for every driver:** Linux 7.4 lets the compiler throw away what a built-in driver does when it leaves (`module_exit`). So no grafted
  driver ever ran its own goodbye; `xe` then waited for ever for a thread of its own. `kernel/include/linux/init.h` keeps those functions now.
- Again afterwards, because shared files grew: `lxedu` three rounds on four processors and two on one, 50 right and 1 wrong each time (that disc lacks our
  test firmware file). `lxvgem` three starts and stops, and the door test on four processors: 9,512 right, 0 wrong. AMD's and NVIDIA's drivers weren't built again.
- Once more after joining with the NVIDIA and network threads: door test 12,100 right, 0 wrong, `lxedu` as before, `lxxe` 3 of 3.
- Two new options for every driver: `graft.talkative=1` writes Linux's debug messages to the log too, `graft.picture=1` shows a paw while a graphics driver runs as a plain service.
- `video_glue.c` can now give NT a picture that isn't in one piece of real memory, takes interrupts (messages first, the wire otherwise) and reads the
  driver's options. The interrupt code moved to `core/interrupt_nt.c`, for both frames. Afterwards PawOS's desktop ran on `lxi915v` (pretend laptop screen
  1920x1080 with four processors, pretend HDMI 1680x1050 with one) and on `lxbochs`; `lxi915` 4 of 4 with the laptop screen, `lxxe` 3 of 3, `lxvgem` 3 of 3,
  `lxedu` as before. AMD's and NVIDIA's drivers must be joined again, `kernel/drm.c` changed.
- A second pretend chip, a Lunar Lake for `xe`: `lxxe` shows its picture, 5 of 5 with one screen and 3 of 3 with two, and PawOS's desktop runs on `lxxev`
  (four, two and one processors). For that `kernel/drm.c` now feeds every screen that is plugged in, `perf_pmu_register` nods instead of saying no, and
  `firmware_class.path` without a drive's letter counts from PawOS's folder. Afterwards again: `lxi915` 3 of 3, `lxi915v` desktop with two processors,
  `lxvgem` 3 of 3, `lxbochs` starts PawOS's screen.
- Every monitor is a screen of its own (`kernel/drm.c`, `video/video_glue.c`, and `videoprt` for the second one's settings): with `lxi915v` on the pretend
  laptop with HDMI, PawOS's desktop went over both, showed the same on both, was only on one, only on the other, and back. The HDMI cable came out and
  went in while the desktop was on both, and while it was only there: then it moved to the laptop's own screen. After that the two screens have changed
  their numbers until the next start, so Win+P's "PC screen only" means the monitor. On the way: `i915` told us a wrong address for the picture when it
  was asked a second time, so every change of size could write into foreign memory. Now the first answer counts.
  Not tried with a card that has its own memory (AMD, NVIDIA).
- Monitors that come and go (`kernel/drm.c`, `cable()`): tried with `lxi915v` and `lxxev` on PawOS's desktop. While no screen is there, the card goes on
  showing, so that NT can go on drawing into the same memory. For Intel's and NVIDIA's settings `CONFIG_DRM_CLIENT` is now on, or Linux wouldn't tell us;
  NVIDIA's driver hasn't been built with it yet. Afterwards `lxi915` and `lxxe` 3 of 3.
- Intel's Vulkan driver from Mesa runs on the door, with i915 and xe, on the pretend chips, which don't draw: `modules/pawos3d-intel/README.md`.
- New words for everybody, for now only read: groups of interrupt numbers a driver hands out itself (`irq_alloc_descs`), `platform_device_alloc`, `vmap_pfn`,
  `apply_to_page_range`. A program's call into a driver now has a stand-in for `current->mm`, so a driver that looks there doesn't crash.

## Everything joined (December 31, 2026)

USB core, seven Wi-Fi families, Nouveau, i915, xe and amdgpu in one tree, Linux 7.4. QEMU without KVM, 2 cores, no real cards.

- `lxamdgpu`, `lxnouveau`, `lxvgem`, `lxi915`, `lxxe`: three starts and stops each. Door test on `lxvgem` 16,778 right, 0 wrong; `share` 82 right, 0 wrong.
- `lxigb` alone, and `lxe1000e` with the pretend Wi-Fi card in one PC: 10 of 10 pings each.
- `start-wifi` from a USB stick, 2 and 4 cores: joins the pretend network. The machine cut off in the middle of a start: it comes back with the driver off,
  asks for one restart, and works again after that.
- **A network card switched off** (`DIF_PROPERTYCHANGE`, `tests/onoff.c`): PawOS crashed, because tcpip kept asking the card things after `MiniportHalt`. PawOS's NDIS
  has a cure of its own since fb064232d. The glue doesn't rely on it any more: NDIS's calls knock first (`Enter`), Halt waits for them, and the adapter's memory stays
  until the driver leaves. Tested on an older NDIS without the cure: five times off, no crash. **Switching on again fails there with error 31** and needs a restart.
- **The 2 GB window**: with 3 GB of memory or more the first version stopped PawOS at its very start, because a size was calculated in 32 bits. An earlier "it starts" in
  this file's history was worth nothing: the disc loads `ntkrnlmp.exe` and only `ntoskrnl.exe` had been replaced. Fixed; the desktop comes up with 3 and 8 GB, 4 cores, BIOS.

Not tested here: `lxedu`, `lxvirtio`, `lxbochs` and Nouveau on the pretend GTX with everything joined, `lxr8169` and `lxigc` with any card at all.

## AMD's driver on a pretend Vega 8 (December 31, 2026)

`tests/pretend/pawvega.c` is a device for QEMU that answers like the Vega 8 in a Ryzen 5 3550H (1002:15D8): registers, firmware loading, rings, page tables,
interrupts, a video BIOS from ACPI (`make-vfct.py`). It says yes to much that a real chip might refuse, so a pass here proves our translator, not the chip.
**Nothing in this table has met a real card.**

| | What was seen |
|---|---|
| Start, gentle settings | Whole driver starts, door opens. One and four cores, UEFI, behind a PCI Express bridge, from the USB stick |
| Work (`tests/amdjob.c`) | 300 rounds on the 3D, compute and copy rings, 64 MB to the card's memory and back: all right |
| `door` | 9,054 right, 0 wrong |
| Start and stop twice, then start again | works; `kernel/sched.c` closes the work queue that the driver itself forgets |
| One in seven interrupts lost | the driver notices by itself, all jobs right |
| Told it is a real PC (`-cpu max,-hypervisor`) | works with the memory laid out as in a laptop. NT refuses the 2 GB window, the driver manages without |
| Video part on | the pretend chip has none: the driver gives up cleanly, PawOS lives on |
| The card's own files (`tests/cardfiles.c`), through `\\.\PawCard0\files` | `gpu_busy_percent`, `pp_dpm_sclk`, `hwmon/temp1_input`, `hwmon/freq1_input`, `vendor` answer, and Overpaw shows them: graphs, clock slider, name |
| Every touch written down (`graft.steps=1`) | about 1,800 lines, each on the disk before the touch happens. `tools/steps.py` names registers and functions |

Not tested: a real chip, a picture on the screen, sleep, the restart timer of AMD mainboards (`sp5100_tco`).

The Realtek cable driver (`lxr8169`) met a pretend card too (`tests/pretend/pawcable.c`): address, 2 MB out and back, all right on four cores.

## Next, on the way to AMD graphics

AMD's driver has been built against the new translator, all of it. What is missing, what is too weak and what the firmware's licence
says: [amd-count.md](amd-count.md).

1. What else the first real chip needs: [first-card.md](first-card.md).
2. **Move the network driver** onto the newer translator, so that one is enough.
3. **Mesa on the door**, with `lxvirtio`: the first real 3D library that uses it.
4. **AMD's screen glue**: today `lxamdgpu` only has the plain frame, NT couldn't draw on it.
5. Values for a card at its start (`StartValues`): power limit, deep sleep off, PCI Express speed.
6. A real chip, with Fett there.
