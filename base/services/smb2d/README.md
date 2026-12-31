# Shared folders of other computers

PawOS opens folders that a NAS, a Windows PC or a Linux PC with Samba shares: `\\server\share`, with or without a drive
letter. SMB 2 and 3 only. SMB 1 is old and unsafe and isn't in here.

## The parts
| Part | Where | What it does |
|---|---|---|
| `smb2rdr.sys` | `drivers/filesystems/smb2rdr` | The file system. Turns what programs ask into small orders for the service |
| `smb2d.exe` | here | The service. Connects, signs, encrypts, remembers passwords, finds servers |
| libsmb2 | `sdk/lib/3rdparty/libsmb2` | The language itself, by Ronnie Sahlberg. Our changes: `reactos/CHANGES.md` there |
| `smb2np.dll` | `dll/win32/smb2np` | Tells Windows programs about it (the `WNet...` functions) |
| Map, Browse, Disconnect | `dll/shellext/netplwiz` | The windows, with XP's names |
| My Network Places | `dll/win32/shell32/folders/CNetFolder.cpp` | Servers, then what they share |
| `net use` | `base/applications/network/net/cmdUse.c` | The same by typing |

In this folder: `smbfs.c` is all of the file work and knows nothing about Windows, so it is tested on Linux. `work.c`
carries orders from the driver to it, `logins.c` keeps names and passwords, `pipe.c` answers `smb2np.dll`, `netfind.c`
finds servers. `sdk/include/reactos/pawshares.h` is what the parts say to each other.

## Safety
- With a name and password the connection is encrypted when the server can, else signed, never neither. A server that
  can't prove it knows the password is refused, and so is an answer without a signature.
- Somebody in between who crosses out the newer versions is noticed (3.1.1 by itself, older ones by asking afterwards).
- Passwords are remembered only when the box is ticked. They are in the LSA's secrets, not in the registry as text, and
  each user only gets their own.
- Guests are never signed or encrypted, that's how the protocol is. Public folders on a home server are like that.
- Finding servers asks the home network (mDNS, LLMNR, NetBIOS, WS-Discovery). Nothing goes to the internet, and nothing
  listens: the firewall only lets in the answers to our own question.

## Tests
- `tests/run_smbfs_test.sh all` (Linux, root, Samba): eight kinds of servers side by side, half a minute, with the memory
  checker on. `tests/meddler.py` is the somebody in between.
- `tests/netfind_test.c`: finds servers on the network it runs in.
- Inside PawOS: `net use`, 93 file checks (64-bit and 32-bit), a stress run, a restart and a shutdown in the middle of
  writing, on FAT32 and Btrfs. The emulator moves about 2 MB a second, encrypted or not; real speed isn't measured yet.
- So far: QEMU only, against Samba. Never a real NAS, a real Windows PC or a real Wi-Fi yet.

## Not there yet
- Sharing a folder *from* PawOS is a service of its own: `base/services/pawshare`.
- AES-GCM and AES-256: AES-128-CCM is what we speak. A server that only takes the others gets a signed
  connection, or none if it insists on encryption.
- News about changes other PCs make in an open folder (F5 shows them). Changes from this PC show at once.
- Hard links, extended attributes, DFS (company networks), Kerberos, IPv6.

## Traps
- Start and stop: the service has a low shutdown level, so programs can save to a network drive until the very end. Asking
  a stopped service manager to start us waits for ever; closing a drive therefore never does that.
- Shell32 and netplwiz texts: ninja misses changed `lang/*.rc` and `.rgs` files. Delete the module's `*.rc.res` first.
