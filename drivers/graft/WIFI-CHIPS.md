# Wi-Fi chips

Linux's own Wi-Fi drivers for home PCs, unchanged (Linux 7.4). PCI Express and M.2 cards only: USB sticks need the USB bridge first.

**No real chip has met any of these drivers yet.** They are built, and they load. That is all we know.

| Driver | Chips | Cards it knows | Firmware |
|---|---|---|---|
| `lxiwlwifi` | Intel, Wi-Fi 4 to 7: Centrino N, 7260, 8265, 9260, 9560, AX200, AX201, AX210, AX211, BE200, BE201 | 86 | yes |
| `lxrtw89` | Realtek, Wi-Fi 6 and 7: 8851BE, 8852AE, 8852BE, 8852BTE, 8852CE, 8922AE, 8922DE | 12 | yes |
| `lxrtw88` | Realtek, Wi-Fi 5: 8821CE, 8822BE, 8822CE | 5 | yes |
| `lxmt76` | MediaTek: MT7610, MT7612, MT7615, MT7663, MT7902, MT7920, MT7921, MT7922 (also AMD RZ608, RZ616), MT7925, MT7927, MT7928 | 23 | yes |
| `lxath9k` | Atheros, Wi-Fi 4: AR9280 to AR9485, QCA9565 | 15 | no |
| `lxath10k` | Qualcomm Atheros, Wi-Fi 5: QCA6174, QCA9377, QCA988x, QCA9984 | 9 | yes |
| `lxath11k` | Qualcomm, Wi-Fi 6: QCA6390, WCN6855, QCN9074 | 3 | yes |
| `lxath12k` | Qualcomm, Wi-Fi 7: WCN7850, QCN9274, QCC2072 | 3 | yes |

Not here: Broadcom, Marvell, Ralink, Realtek's Wi-Fi 4 cards (`rtlwifi`), Intel 3945 and 4965 (`iwlegacy`), MediaTek's router chips (MT7915, MT7996).
Bluetooth on the same chips is a separate driver.

The firmware comes from linux-firmware and stays out of this repository. It belongs in `system32\drivers\firmware`, with Linux's names
(`iwlwifi-cc-a0-77.ucode`, `rtw89\...`, `mediatek\...`, `ath10k\...`). The log names every file a driver missed.
`tools/wifi-firmware.py` gathers it, with the licences.

## What was seen (December 31, 2026)

In QEMU, disc 77b59c6b, one core (`lxath11k` with the mailbox test: two). QEMU's practice card (`-device edu`) was made to carry each chip's number, so PawOS picks the driver by itself.
The card then answers nonsense, and the right thing to do is to say so and leave.

| Driver | Pretended to be | How far it came |
|---|---|---|
| `lxiwlwifi` | 8086:2723 (AX200) | "HW_REV=0xFFFFFFFF, PCI issues?", left cleanly |
| `lxrtw89` | 10ec:b852 (8852BE) | asked for its firmware, found no second memory window, left cleanly |
| `lxmt76` | 14c3:7961 (MT7921) | asked for its firmware, "driver own failed", left cleanly |
| `lxath9k` | 168c:0030 (AR9300) | took its interrupt as a message, "Could not read hardware revisions", left cleanly |
| `lxath10k` | 168c:003e (QCA6174) | "failed to wake target", left cleanly |
| `lxath11k` | 17cb:1103 (WCN6855) | "Unsupported SOC hardware version", left cleanly |
| `lxath12k` | 17cb:1107 (WCN7850) | "Unknown hardware version", left cleanly |

After each of them the translator's own count was: no memory lost (before the mailbox test was added).
The mailbox for Qualcomm's chips: at every start of `lxath11k` and `lxath12k` one end asks for a service, finds it and gets the right answer to a question (`selftest.c`). Seen in `lxath11k`.
Linux's list of nodes keeps two small pieces of memory after that, once for each start; the translator frees them when the driver goes.

After the changes to shared files: `lxe1000e` and `lxigb` got an address and pinged, `lxpretend` joined its WPA2 network and pinged. Two cores.
`lxe1000e` says "MSI interrupt test failed, using legacy interrupt" and then works; whether it said that before wasn't checked.

`tests/start-wifi.c` with the Intel driver on the live desktop: finds the pretend AX200, then can't copy the driver, because the disc is read-only. It needs an installed PawOS; not tried there with these drivers.

**Not tested:** loading firmware into a chip, a scan, joining a network, speed, sleep, two cards at once, more than two cores, 5 and 6 GHz rules, switching a card off while in use.

## WPA3 (December 31, 2026)

All Wi-Fi drivers join WPA3 networks with a password. The handshake is ours, `kernel/families/wifi/sae.c`: group 19 only (every WPA3 network must have it),
both ways from the password to the key ("hash to element" and the older "hunting and pecking"), a busy access point's token, always the same steps on the curve so that
timing tells nothing. `join.c` prefers WPA3 when a name has both, and doesn't fall back to WPA2 if WPA3 fails. The messages that manage a connection are protected for
WPA3, and for WPA2 if the access point can.

**Seen, outside PawOS:** the numbers of the 802.11 standard's example come out right, and 400 joins against hostapd's own code: no difference, wrong passwords and mangled letters included.

**Seen, in QEMU with the pretend radio** ("PawNet 3", or "PawNet" for WPA2; the access point is ours too, so it shares our misunderstandings):

| Network | Cores | |
|---|---|---|
| WPA3, the newer way, token | 4 | on the network, address, new group key every 20 s, forged "please leave" every 15 s ignored |
| WPA3, the older way (`old_wpa3=1`), token | 1 | on the network, address |
| WPA3, wrong password | 1 | "WPA3 says the password is wrong", nobody gets in |
| WPA2 with protected management frames (`protect=1`) | 1 | as the first line |
| WPA2 | 4 | on the network, address |

**Not there:** company sign-in, WPA3's group 20 and up, "Enhanced Open" (OWE), networks that take only the SHA-256 kind of WPA2, 6 GHz networks (they need the newer way, which is here, but nothing was tried), fast roaming, passwords in the 64-digit form (WPA2 only).

## What these drivers needed

- **Interrupts while they start.** Their chips report "firmware is up" with an interrupt, long before there is a network card. `host_net_early` lets them through.
- **Patience.** The start only begins the work; the network card appears later. `kpi_probe` waits until it is there or the driver gives up, 15 seconds at most
  (`graft_net_patience`, set by the family `wifi-chips`; other drivers don't wait). Until then the PC's own start waits too.
- **A mailbox** (family `qrtr`, only `lxath11k` and `lxath12k`): Linux talks to the computer inside these chips through sockets. `socket.c` has just enough of them for
  Linux's `net/qrtr`: messages inside the driver, no waiting, no limit on how many can pile up.

| Part | |
|---|---|
| `kfifo`, `bsearch`, `dmapool`, `tso`, `page_pool`, `qrtr`, `mhi`, `qmi` | real, Linux's own files |
| `irq_get_irq_data` | real: reads what NT wrote into the card. Read, not seen |
| `pcim_iomap_table` and friends | real, seen |
| Threads with a place to park, `rwlock` variants | real. Parking: read, not seen |
| `dma_alloc_pages`, `dma_map_phys` | real: memory below 4 GB, address in the PC = address for the card |
| Taking a hung card off the bus and finding it again (Intel) | refused, the log asks for a restart |
| Waking the PC, choosing a processor for the interrupt | refused or nods |

## Trap

Linux's setup program leaves out every setting nobody asked for, even those that are normally on. `lxath9k` compiled, linked and loaded without the part
that knows PCI cards (`CONFIG_ATH9K_PCI`). Compare a driver's `Kconfig` for `default y` with `config.h`.
