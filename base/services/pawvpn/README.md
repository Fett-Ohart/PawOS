# VPN connections

`pawvpn.exe` is the service behind every VPN connection in PawOS. It is registered as **RasMan** ("Remote Access
Connection Manager"), because that's the name programs look for, and starts when somebody connects.

| Part | What it does |
| --- | --- |
| `base/services/pawvpn` | Holds the connections, their secrets, the routes and the name servers |
| `drivers/network/dd/wintun` | The virtual network card |
| `dll/win32/rasapi32` | The functions Windows programs call (`RasDial`, `RasEnumConnections`...) and the phonebook |
| `dll/win32/rasdlg` | Connect window, New Connection Wizard, status, properties |
| `base/applications/network/rasphone`, `rasdial` | The windows as a program, and the command line |
| `dll/shellext/netshell/vpn.cpp` | VPN entries in Network Connections, the icon beside the clock |

## Which kinds

- **WireGuard** (`wg.c`, `wireguard.c`): from a `.conf` file, as VPN providers and home routers hand out.
- **SSTP** (`sstp.c`, `sstplink.c`): Windows servers' VPN over port 443, with user name and password (MS-CHAP v2).
  The server's certificate must be trusted, and nothing is sent before that is checked.

Not yet: IKEv2, L2TP, OpenVPN, sign-in with a certificate or a second factor (EAP), IPv6 inside the tunnel, a
"kill switch". OpenVPN's and WireGuard's own Windows programs bring what they need themselves. A connection stays up
when its user logs off.

## How it works

- Programs talk to the service through `\\.\pipe\pawvpn` (`sdk/include/reactos/pawvpn.h`). Who may use or see a
  connection is checked there.
- The phonebook (`rasphone.pbk`) has only the name, the server and the kind. Keys and passwords stay with the service.
- If everything goes through the tunnel, two routes of half the internet each go before the normal one, and only the
  tunnel's name servers are asked. The normal route isn't touched, so nothing is broken if the PC loses power.
- The way to the server itself keeps going through the real network card.

## Tests on Linux

`test/test.sh` checks the WireGuard part against the real `wireguard-go` and the numbers of its papers.
`test/sstptest.c` compares the sign-in with RFC 2759 and 3079, `test/sstp_linux.c` connects to a real SSTP server
(tried with SoftEther).
