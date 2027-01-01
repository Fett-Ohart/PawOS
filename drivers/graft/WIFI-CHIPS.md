# Wi-Fi chips

Linux's own Wi-Fi drivers for home PCs, unchanged (Linux 7.4), for cards, laptops and USB sticks. They are there for the first day: dependable before fast. The maker's own driver wins over them.

**First real chip: an RTL8822CE (10EC:C822, `lxrtw88`) in an HP laptop, 31 December 2026.** It saw the networks around it, joined a WPA2 network and began a download. Then the router threw it out every few seconds, reason 2: message 4 of the handshake left encrypted, see "Message 4" below. That is repaired, and in the laptop's next log the handshake is clean. But the router still threw it out, after 52 seconds and then after 0.7, see "Two doors" below. **No other real chip has met these drivers.** They are built, and they load. That is all we know.

**Message 4.** Many chips send from a queue of their own, and Linux looks for the key only when a frame leaves it (`ieee80211_tx_dequeue`). `join.c` queued message 4 and put the key in at once, so the router got a frame it couldn't read yet. Now messages 2 and 4 go through Linux's control port, marked "don't encrypt", also when message 3 comes again. Later changes of keys stay encrypted. The pretend radio can show it: `late=400` sends that many milliseconds late, `deaf=2` loses message 4 twice; a router that gets no message 4 repeats message 3 and then says reason 2, as real ones do.

**Two doors.** Many routers have one name for two bands and want guests that can to use 5 GHz. A guest that doesn't understand their hint is thrown out of the slow band until it comes in on the fast one; with hostapd's `deauthenticate` that is reason 2, unless the router says another one. We took the loudest access point, and up close that is the slow one. Now 5 GHz wins as long as it has -72 dBm, and whoever threw us out goes last for 1 to 16 minutes (`worth` and `got_kicked` in `join.c`). The log names every access point with the right name and says how long we were in. The pretend radio kicks like that with `steer=20`, with the fast band far away with `quiet=1`. Whether this was the HP's trouble, its next log has to say.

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
| `lxbrcmfmac` | Broadcom, Wi-Fi 5 and 6: BCM4350, 4356, 43570, 4358, 4359, 43602, 4366, 4371. Apple's own (4355, 4364, 4377, 4378, 4387): Apple doesn't let anybody pass on the firmware | 27 | yes |
| `lxbrcmsmac` | Broadcom, Wi-Fi 4: BCM4313, 43224, 43225 | 6 | yes |

USB sticks, through the USB bridge (`kernel/families/usb`, `usb-net`):

| Driver | Chips | Sticks it knows | Firmware |
|---|---|---|---|
| `lxrtw88u` | Realtek, Wi-Fi 5: 8811AU, 8812AU, 8814AU, 8821AU, 8811CU, 8821CU, 8822BU, 8822CU, 8723DU | 133 | yes |
| `lxrtw89u` | Realtek, Wi-Fi 6 and 7: 8851BU, 8852AU, 8852BU, 8852CU, 8922AU | 65 | yes |
| `lxrtl8xxxu` | Realtek, Wi-Fi 4: 8188CU, 8188EU, 8188FU, 8192CU, 8192EU, 8192FU, 8710BU, 8723AU, 8723BU | 121 | yes |
| `lxmt76u` | MediaTek: MT7610U, MT7612U, MT7663U, MT7921AU, MT7925U | 52 | yes |
| `lxmt7601u` | MediaTek MT7601U | 17 | yes |
| `lxrt2800u` | Ralink: RT2870, RT3070, RT3572, RT5370, RT5572 and more | 276 | yes |
| `lxath9ku` | Atheros: AR9271, AR7010, AR9170 | 55 | yes |
| `lxbrcmfmacu` | Broadcom: BCM43143, 43236, 43242, 43569, 4373 | 9 | yes |
| `lxusbnet` | Not Wi-Fi: adapters for a network cable. Realtek RTL8152 to 8157, ASIX, and everything that follows the common rules (CDC ECM and NCM) | 47 and two kinds | Realtek: optional |

Not here: Broadcom chips without an open driver (BCM4352, 4360, 43142: Broadcom's own Windows driver is the way) or whose firmware nobody may pass on (`b43`: BCM4311, 4312, 4318, 4322, 4331), Marvell, Ralink cards inside a PC, Realtek's Wi-Fi 4 cards (`rtlwifi`), Intel 3945 and 4965 (`iwlegacy`), MediaTek's router chips (MT7915, MT7996).
Bluetooth on the same chips is a separate driver.

The firmware comes from linux-firmware and stays out of this repository. It belongs in `system32\drivers\firmware`, with Linux's names
(`iwlwifi-cc-a0-77.ucode`, `rtw89\...`, `mediatek\...`, `ath10k\...`). The log names every file a driver missed.
`tools/wifi-firmware.py` gathers it, with the licences. The extras box in Setup gets it for people: `media/pawos/EXTRAS.md`.
Only `regulatory.db`, which channels are allowed in which country, comes with PawOS: its licence (ISC) lets everybody pass it on.

## Dependable before fast

Every driver starts with settings against its best known troubles, compiled in with `OPTIONS` in its `CMakeLists.txt`. They only cost battery and a little speed:

| Driver | |
|---|---|
| `lxrtw88`, `lxrtw88u` | no deep sleep, no PCIe power saving, a stick isn't switched over to USB 3 |
| `lxrtw89`, `lxrtw89u` | no power saving of the radio or of PCIe |
| `lxiwlwifi` | always awake |
| `lxmt76` | no PCIe power saving |

The registry value `Options` comes after them, so it can say otherwise.

**The maker's driver wins.** `tools/make-inf.py` names our cards as "compatible" only and dates every driver 2001: setupapi takes a maker's exact match first, then the newer date.
`PawOS = 1` in `[Version]` is how programs recognize our drivers.

**A driver that takes PawOS down steps aside** (`core/guard_nt.c`, every network driver): a small file, `system32\drivers\NAME.starting`, goes onto the disk before the card
is touched and comes off after a quiet minute, an orderly failure or a shutdown. A file and not the registry, because at a normal start drivers come before the registry may be
written. A note found at the start is a strike: the driver stays off this time and tries again the next. After three in a row it stays off
until somebody deletes `Strikes` in the driver's registry key. On a live stick, which forgets its registry, the strikes lie in `NAME.strikes` beside the note; delete that file to try again. A disc can't be written, so nothing is guarded there.
Drivers marked `CAREFUL` stay off on sticks and discs. `-DGRAFT_ALL_ON=ON` lifts that for a test stick and gives every driver a log, `\SystemRoot\pawgrafts-NAME.log`.
`NOGRAFT` among the start menu's options keeps them all off. `NAME.satout` says that a driver stayed off because of a note; it goes away after a good start.
Notes stay for a minute, so a freeze in the first minute counts for every driver that started then.

Seen on PawOS installed on a Btrfs disk, with a pretend radio told to crash (`fall=1`): crash, desktop, crash, desktop, crash, desktop, then it stayed off for good.

**Changing over, seen on the same PC:** a maker's driver (exact number, newer date) put in with `UpdateDriverForPlugAndPlayDevices` took the card from ours and was online after a restart.
Back: the same call with our .inf and `INSTALLFLAG_FORCE`, then a restart, online again. Uninstalling the card (`DIF_REMOVE`) and deleting the .inf is not a way back yet:
PawOS keeps the maker's driver on the card. PawOS also says "no restart needed" where one is needed.

## USB: known gaps

- Sticks that first show up as a CD drive with the maker's driver on it. Linux leaves the switching to a program (`usb_modeswitch`); PawOS has none.
- Sticks with Bluetooth on board: our Wi-Fi driver takes the whole stick, so its Bluetooth stays dark.
- Sleep.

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

**USB**, on tonight's PawOS (6e52b7ee95f), December 31:

- `lxusbnet` with QEMU's `usb-net`: address and ping with 2 and 4 cores; pulled out while pinging and plugged in again with 4 cores: back online by itself. Before the fix in `bridge.c` (nothing
  ends while it is being handed in) pulling it out froze PawOS.
- Seven pretend sticks at once (`graft-vm/sticks.py`: the right number, and only zeros to say), one for each Wi-Fi driver except Broadcom's: PawOS picked the right driver for each, the driver
  gave up, and nothing was left behind.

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

Broadcom's `brcmfmac` has a whole Wi-Fi of its own on the card. If its firmware can do WPA3, the card does all of it (`GRAFT_WPA3_THEIRS`, never run yet); if not, only WPA2 is tried.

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

## Later the same day, after the last rebuild

In QEMU with PawOS 6e52b7ee95f: WPA3 (4 cores), WPA2 (2 cores) and `lxe1000e` (2 cores) each got an address and three of three pings.
`lxbrcmfmac` as 14e4:43ec and `lxbrcmsmac` as 14e4:4727 on the practice card, `lxbrcmfmacu` as a pretend stick 0a5c:bd27: right driver, no sense from the "chip", left cleanly.

PawOS also has its own old driver for the Intel 82574L (`nete1000e.inf`, an exact match), so it wins over `lxe1000e` there, and in the same QEMU it got no address.

## The files for Setup's box "proprietary drivers"

`tools/wifi-firmware.py LINUX-FIRMWARE.git OUT REGULATORY.DB ITS-LICENCE` gathers the files (295 and their licences) and writes two lists: `wifi-files.txt` (target below
`system32\drivers\firmware`, size, SHA-256, drivers, place in linux-firmware, licences) and `wifi-cards.txt` (driver, hardware id, from our .inf files). They lie outside the repository, in a folder "PawOS Extras".
A driver asks for its file once, when it starts: copy the files before the cards are installed, or restart afterwards. MediaTek's stay separate files, never part of `reactos.cab`.
