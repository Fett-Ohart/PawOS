# Several processor cores in 64-bit PawOS

64-bit ReactOS only ever starts one processor core. This branch starts all of them.

**In the boot menu** you choose: "one processor core, safest" uses the old kernel (`ntoskrnl.exe`, `hal.dll`), "all processor
cores, new" uses the multiprocessor one (`ntkrnlmp.exe`, `halmp.dll`). The first is what starts by itself, so there is always
a way back.

## Where the code comes from

Most of it is by **Kreijstal** (github.com/Kreijstal/reactos, GPL), with parts by Justin Miller and Ahmed ARIF, on top of the
ReactOS project's work. Each of their commits is here with its author's name and the line "(cherry picked from commit ...)".

- Everything up to their commit 4b3b494356a (November 6, 2026) could come along. Newer ones came only after we read them.
- Left out, because their text or code describes how Windows does it inside: 835fab509, 4125de679, 6802b6b92, 10a5172e9,
  c7726ca54, 9025521c5, 7fbe19eec, e80b637cd, 672b8a017, 5c06b1dbadf. **Don't bring these in with a later merge.**
- Written by us instead: holding the CMOS lock while the clock interrupt is acknowledged, a bigger pool of bounce buffers.
- Our own fixes, useful to anyone with this code:
  - turn the processor caches on in the cores we start (`hal/halx86/smp/amd64`, `apentry.S`)
  - lock the right BCB when two cores pin the same cached data (`ntoskrnl/cc/pin.c`)
  - count the extra page of unaligned disk transfers above 4 GB (`dma.c`, `pciidex/pdo.c`)
  - read the whole processor table when it crosses a page (`halacpi.c`): only 7 of 12 cores were found
  - use more than 8 GB of memory (FreeLoader's `mm.h`), and start with more than 21 GB (`mm/amd64/init.c`)
  - show the right amount of memory above 4 GB (`kernel32`), and one graph per core in Task Manager
  - start with 64 cores and 128 GB: the cache list was used before it was set up (`cc/view.c`), and the size of the first
    kernel memory block no longer fit in 32 bits (`mm/ARM3/pool.c`)
  - auto-complete (`browseui`) changed folders while another core was still listing the old one, which crashed the desktop
  - network: a full send queue was never emptied again (`ndis`, `e1000`), and two locks were taken in opposite order
    (`tcpip`, found and fixed by the graft work)
- Newer network fixes by Kreijstal, taken after reading them: 1dc53a0e5, 3bab3a5de, e6fe678ce, 806158c35.

## Tested

In QEMU without hardware acceleration, live disc:

- 60 seconds of our stress test (threads, memory, files, registry, starting programs) with zero failures: 1, 2, 4 (6 GB),
  8 and 12 cores (16 GB). 1 and 4 cores were repeated on the last build.
- 64 cores with 128 GB: starts, full desktop, Task Manager shows 64 graphs and 134217152 K of memory. Getting there takes
  about 25 minutes, because 64 pretend cores share 4 real ones. 64 is the most this kind of kernel can handle.
- Network on 4 cores through `e1000`: 20 rounds of 5 MB out and back, every byte right, on two machines.
- Typing long paths fast in the Run box on 8 cores: crashed in round 1 before the auto-complete fix, 38 rounds clean after.

## What drivers can count on

- `KeSetTargetProcessorDpc`, `KeSetSystemAffinityThread` and `KeIpiGenericCall` are there and used by the kernel itself.
- **All device interrupts go to core 0.** The work they start can run on any core.
- **The clocks of the cores are not lined up.** `KeQueryPerformanceCounter` can disagree between cores on a real PC whose
  cores started at different times. In a virtual machine they agree.
- One group of at most 64 cores.

## Not done yet

- A real PC. Everything so far ran in QEMU, without hardware acceleration.
- Lining up the core clocks (above), spreading device interrupts over the cores, putting cores to sleep to save power.
- USB storage, USB and older network drivers have locking fixes in Kreijstal's tree that don't fit ours yet.
