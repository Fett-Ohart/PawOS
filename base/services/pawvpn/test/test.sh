#!/bin/bash
# Tests wg.c on Linux against wireguard-go, the reference program. Needs root, wireguard-go, wireguard-tools, libssl-dev.
set -e
cd "$(dirname "$0")"
gcc -O1 -g -fsanitize=address,undefined -Wall -Wno-pointer-sign -o /tmp/wgtest linux.c ../wg.c ../wgcrypto.c ../x25519.c -lcrypto
hex() { base64 -d | od -An -v -tx1 | tr -d ' \n'; }
a=$(wg genkey) b=$(wg genkey) s=$(wg genpsk)
ip link del pawtest 2>/dev/null || true
wireguard-go -f pawtest >/dev/null 2>&1 &
trap "kill $!" EXIT
sleep 1
wg set pawtest listen-port 51999 private-key <(echo "$b") peer "$(echo "$a" | wg pubkey)" preshared-key <(echo "$s") allowed-ips 10.99.0.2/32
ip addr add 10.99.0.1/24 dev pawtest; ip link set pawtest up
rm -f /tmp/wgtest.ask
( while [ ! -f /tmp/wgtest.ask ]; do sleep .2; done
  # Forget the keys on that side, so that it has to ask for new ones
  p=$(wg show pawtest endpoints | cut -f2); k=$(echo "$a" | wg pubkey)
  wg set pawtest peer "$k" remove; wg set pawtest peer "$k" preshared-key <(echo "$s") allowed-ips 10.99.0.2/32 endpoint "$p"
  ping -c 2 -W 2 10.99.0.2 >/dev/null 2>&1 || true ) &
/tmp/wgtest "$(echo "$a" | hex)" "$(echo "$b" | wg pubkey | hex)" "$(echo "$s" | hex)" 51999 10.99.0.2 10.99.0.1
