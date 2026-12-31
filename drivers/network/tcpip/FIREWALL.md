# The PawOS firewall

On by default. It keeps uninvited network traffic out and stays out of your way otherwise.

| Traffic | What happens |
| --- | --- |
| Anything this PC starts, and the answers to it | Goes through |
| Anything uninvited from outside | Dropped without an answer, so the PC looks like it isn't there |
| Uninvited, but for a program you said yes to | Goes through to that program |
| Pings from outside | Not answered |
| Traffic inside the PC (127.0.0.1) | Never touched |

When another computer knocks on a program that is waiting for connections, PawOS asks once: let it in, or keep it
out? Until you answer, it stays out. Programs in `system32` never cause a question, they just stay closed.
Change your mind in Control Panel > Firewall.

## Where things are

| Part | File |
| --- | --- |
| The firewall itself | `tcpip/firewall.c`, hooks called from `ip/network/ip.c` (in) and `ip/network/transmit.c` (out) |
| Its window and the question | `dll/cpl/firewall`. The firewall works without it. |
| What the two say to each other | `sdk/include/reactos/drivers/pawfw/pawfw.h` |
| Settings | `HKLM\SYSTEM\CurrentControlSet\Services\Tcpip\Parameters\Firewall`: `Enabled` (0 = off, anything else or missing = on), and `Programs`, one value per program (1 = let in, 0 = keep out) |

Only the system and administrators can read or change the settings through the driver.

## How it decides

It remembers up to 16,384 conversations that this PC started: TCP for a day of silence, UDP for two minutes, pings for
30 seconds, and 10 seconds for the answers to a question sent to everyone on the network. Only outgoing traffic creates
an entry, so a flood from outside can't push yours out. Error reports are let in only if they quote something we sent.
Pieces of a split message are put together first and checked as a whole.

## What it does not do yet

- It doesn't stop programs on this PC from going online.
- A rule belongs to a program's path. Whoever can replace the file inherits the rule.
- A program that runs as administrator can turn it off, and today everyone is an administrator.
- Connections that are already open stay open when you choose "Keep out" or turn the firewall back on.
- Programs that ask Windows about the firewall (`hnetcfg.dll`) still hear "off", and can't add rules themselves.
- IPv6 is not covered, because PawOS throws all of it away.
- The window is in English only.
