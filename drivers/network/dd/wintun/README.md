# Wintun

A virtual network card: what PawOS sends into it comes out in a program, and
back. VPN connections (`base/services/pawvpn`) use it.

- From: https://git.zx2c4.com/wintun, version 0.14.1, commit
  bfef136abfa1665c2592be09a7e383d646cdbe6e, folder `driver`. GPL-2.0,
  Copyright (C) 2018-2021 WireGuard LLC.
- Built here from the source, not the ready made file: that one has a licence
  of its own.
- Changed: `__try` as our compilers know it (`TunLockUserPages`), casts GCC
  asks for, the call that asks for non-executable pool, and the INF file (no
  catalog, for 64-bit and 32-bit PCs).

Programs that bring their own `wintun.dll` (WireGuard, OpenVPN, Tailscale) find
this driver and use it, because its date and version aren't older than theirs.
They need no calls that PawOS lacks: `CreateUnicastIpAddressEntry` and its
relatives in `iphlpapi` were the last ones.
