# Sharing a folder from PawOS

Right-click a folder or a drive, "Sharing and Security...", tick "Share this folder on the network". Other PCs in the home
then open it as `\\address\name`. Off until somebody does that: no service runs and no port is open.

## The parts
| Part | Where | What it does |
|---|---|---|
| The core | `server.c`, `secrets.c` | SMB 3 itself. Knows nothing about Windows, so it is tested on Linux |
| Files | `files.c` | Opens, reads, writes, lists, renames, step by step below the shared folder |
| The service | `service.c` | Listens on the home network's address only, TCP 445, and keeps the limits |
| Settings | `settings.c` | What is shared, with whom and where. The window uses the same file |
| The window | `dll/shellext/ntshrui` | The Sharing tab and the menu entry |
| The door | `drivers/network/tcpip` (`pawfw.h`, `PAWFW_HOME_DOOR`) | Lets neighbours in to that one address and port |

Settings are in `HKLM\SYSTEM\CurrentControlSet\Services\pawshare\Parameters`: `User`, `Shares\<name>`, `Networks\<router>`.
A network is known by its router's hardware address, so a cafe that also uses 192.168.1.x is not taken for home.

## Safety
- SMB 3 only, always encrypted (AES-128-CCM), always with the name and password. No guests, no SMB 1 or 2.
- The password isn't kept, only its NT hash, as an LSA secret (`L$PawSharingPassword`).
- The firewall's door needs a neighbour in the same network, and it closes when the service ends or the address changes.
  The service asks again every few seconds, because a renewed address closes it too.
- Only private addresses (10.x, 172.16-31.x, 192.168.x, 169.254.x) are neighbours, whatever netmask the router hands out.
- Paw Guard's "Keep out" for `pawshare.exe` is stronger than the door.
- Three wrong passwords are free, then that address waits, up to 30 seconds each time. 32 guests at once, 8 per PC; 16
  strangers who haven't signed in, 6 per PC, 30 seconds each.
- Nobody gets out of the shared folder: links and junctions inside it aren't followed, device names are refused.
- PawOS's own folder and the drive it is on can't be shared.
- Whoever knows the password sees everything in the folder. The service reads it as the system, so who owns a file inside
  doesn't matter. The window needs an administrator.
- Anybody may start a service, so it ends by itself when nothing is shared.

## Tests
- `tests/build.sh` (Linux): the core as a server for `smbclient`, and a fuzzer, as a stranger and as somebody signed in.
  `tests/replay.py` sits in between and sends messages twice, with a changed bit, or unencrypted: the server hangs up.
- `tests/outside.sh ADDRESS`: 23 checks from another PC against a running PawOS. What it needs is written at its top.
- Passed on 2026-12-31 in QEMU, fresh installs on FAT32 and Btrfs: all 23, PawOS to PawOS both ways, a restart, a shutdown
  with both PCs connected to each other, a changed and a renewed address, a pulled cable, "Keep out".
  Fuzzers 30 minutes each, 14 million tries.
- Passed again on 2027-01-01 on a fresh Btrfs install of that day's newest version: all 23.
- Never tried yet: a real Windows PC, a phone, a NAS, a real Wi-Fi.

## Not there yet
- Being found by itself. Others type the address that the Sharing tab shows.
- News about changes (other PCs press F5), AES-GCM, IPv6, one password per person.
- `net share` and the NetShare functions don't know these shares, and shared folders have no hand on their icon.
- Paw Guard doesn't check files while they pass through.

## Traps
- The LSA cuts off the last letter of a secret, so it is stored with its final zero.
- Stopping takes a moment. `SharingApply` waits for that before it starts the service again.
- `compat.h` of libsmb2 turns `close` into a macro.
- To look for damaged memory: `GlobalFlag` = `0x70` under Image File Execution Options, for one program.
