# Before AMD's driver meets its first real card

The card to aim at: Radeon RX 6800 (Navi 21, RDNA2, PCI 1002:73BF, `sienna_cichlid` in AMD's code), lent to a virtual machine
running PawOS. Nothing here has been tried. Written on December 31, 2026, with Linux 7.4.

## What must work first

Without these a test would teach us nothing, or do harm:

| | State |
|---|---|
| Several processor cores, or a test machine with just one | one core works, more not tried |
| Real memory types (`set_pages_*`), or the card reads old data | nods |
| PCI Express settings beyond 256 bytes, which the driver wants for the card's size and speed | read, not seen: QEMU's `q35` machine can test it |
| MSI interrupts (one is enough) | read, not seen |
| A window onto more than 4 GB, and memory pieces in large numbers | not tried |
| The card's own BIOS, read from its ROM or handed over by the virtual machine | read, not seen |
| The driver stops by itself when something fails half-way, and leaves again | seen only without a card |
| The driver's log leaves the virtual machine while it runs (serial or debug port) | works |
| The screen part of the frame. The first test can do without: no picture, only the log | not there |

Firmware files, all named `sienna_cichlid_*.bin`: `sos`, `ta`, `smc`, `rlc`, `pfp`, `me`, `ce`, `mec`, `mec2`, `sdma`, `dmcub`, `vcn`. They come from
linux-firmware and go to `system32\drivers\firmware\amdgpu`. Never into this repository.

## In which order

1. Load the driver, let it find out which parts the card has, and stop there. (Read only, nearly.)
2. Firmware and the power processor (PSP, SMU).
3. Memory and one interrupt.
4. A picture on one screen.
5. Leave cleanly, and start again without switching the PC off.

## What could hang the PC that lends the card

- **The card doesn't come back.** After a crash inside the virtual machine the host may not get it reset. Then only switching the PC off helps.
- **No second graphics chip.** While the card is lent, the host has no screen at all. It needs a way in over the network, tried beforehand,
  and a way to give the card back by itself after a time limit.
- **Wrong memory addresses.** The card writes to memory by itself. The host's IOMMU must be on, and the card alone in its group (with its own sound part).
  Then a mistake of ours stays inside the virtual machine. Without it the test doesn't happen.
- **PCI errors** can stop the host even with an IOMMU, for example when a card in a deep sleep is spoken to.
- **Heat and voltage.** The first tests must not write any clock, voltage, fan or power setting. The driver must keep AMD's own defaults.
- Everything on the host should be saved and nothing else running. The host's disks stay out of the virtual machine.

The owner decides, and is there while it runs.
