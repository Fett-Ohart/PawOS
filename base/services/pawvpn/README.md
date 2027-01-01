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
- **IKEv2** (`ikev2.c`, `ikelink.c`, `ikesystem.c`): what Windows, strongSwan and many routers offer, over UDP 500 and
  4500, with user name and password (EAP-MSCHAPv2).
- **SSTP** (`sstp.c`, `sstplink.c`): Windows servers' VPN over port 443, with user name and password (MS-CHAP v2).

With IKEv2 and SSTP the server's certificate must be trusted (`cert.c`), and neither the name nor the password is sent
before that is checked. The wizard makes connections of the type "Automatic": IKEv2 is tried first, and if nobody
answers within 4 seconds or it can't be used, SSTP. A refused password isn't tried a second time. The type can be
chosen in the connection's Properties.

Not yet: L2TP, OpenVPN, sign-in with a certificate or a second factor (EAP), IPv6 inside the tunnel, a
"kill switch". OpenVPN's and WireGuard's own Windows programs bring what they need themselves. A connection stays up
when its user logs off.

### IKEv2 in short

- Key exchange: P-256, P-384, X25519, and numbers of 2048 and 1024 bits. The last one is weak, but it's all that a
  Windows server takes until somebody changes its settings; better ones are always offered first. Encryption: AES-GCM,
  AES-CBC with SHA-1 or SHA-2.
- ESP always goes inside UDP, because that gets through home routers.
- New keys for the packets after 50 minutes, for the connection itself after 7 hours, or when the server asks.
- Left out on purpose: 3DES and single DES, moving to another network without a new connection (MOBIKE), and sending
  our own messages in pieces (they are small; the server's pieces are put together).

## How it works

- Programs talk to the service through `\\.\pipe\pawvpn` (`sdk/include/reactos/pawvpn.h`). Who may use or see a
  connection is checked there.
- The phonebook (`rasphone.pbk`) has only the name, the server and the kind. Keys and passwords stay with the service.
- If everything goes through the tunnel, two routes of half the internet each go before the normal one, and only the
  tunnel's name servers are asked. The normal route isn't touched, so nothing is broken if the PC loses power.
- The way to the server itself keeps going through the real network card.

## Tests on Linux

`test/test.sh` checks the WireGuard part against the real `wireguard-go` and the numbers of its papers.
`test/mschaptest.c` compares the sign-in with RFC 2759 and 3079, `test/sstp_linux.c` connects to a real SSTP server
(tried with SoftEther). `test/ike_linux.c` connects to a real IKEv2 server (tried with strongSwan): it can lose packets on
purpose (`LOSE=15`, in percent) and ask for new keys every few seconds. `test/ikefuzz.c` feeds damaged messages to
everything in `ikev2.c` that reads.
