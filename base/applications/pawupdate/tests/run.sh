#!/bin/sh
# Builds a tiny update from two made-up systems, and lets the core read it: sh tests/run.sh
# Needs gcc, openssl, and Python with zstandard
set -e
here=$(cd "$(dirname "$0")" && pwd); top=$here/../../../..; tls=$top/dll/3rdparty/mbedtls; zstd=$top/drivers/filesystems/btrfs/zstd
out=${OUT:-/tmp/pawupdate-tests}; rm -rf "$out"; mkdir -p "$out"; cd "$out"
tool=$top/media/pawos/update/make_update.py
for v in old new; do mkdir -p $v/files/W/system32 "$v/files/S/Program Files"; done
head -c 300000 /dev/urandom > old/files/W/system32/a.dll; { cat old/files/W/system32/a.dll; echo more; } > new/files/W/system32/a.dll
echo same > old/files/W/b.txt; echo same > new/files/W/b.txt; echo gone > old/files/W/gone.txt; : > new/files/W/empty.dat
yes 'a long and boring file' | head -200000 > "new/files/S/Program Files/boring.txt"
cat > old/registry.inf <<X
[AddReg]
HKLM,"SOFTWARE\\Rune Paw","Same",0x00000000,"x"
HKLM,"SOFTWARE\\Rune Paw","Changed",0x00000000,"old ""quoted"""
HKLM,"SYSTEM\\CurrentControlSet\\Services\\Gone","Start",0x00010001,0x00000002
X
cat > new/registry.inf <<X
[AddReg]
HKLM,"SOFTWARE\\Rune Paw","Same",0x00000000,"x"
HKLM,"SOFTWARE\\Rune Paw","Changed",0x00000000,"new"
HKCR,".paw","",0x00000000,"PawFile"
HKLM,"SYSTEM\\CurrentControlSet\\Services\\New","Start",0x00010001,0x00000002
HKLM,"SYSTEM\\CurrentControlSet\\Services\\New","Needs",0x00010000,"one","two"
X
cat > parts.txt <<X
Part: boring|off|brush|Boring file|A file to try, off until you want it
S\\Program Files\\*
Part: system|always|shield|PawOS itself|Fixes, and what is new
X
python3 "$tool" key test.pem --no-password > /dev/null
python3 "$tool" make --old old --new new --version 0.2 --parts parts.txt --news "$here/run.sh" --key test.pem --out update
flags="-g -w -DMBEDTLS_CONFIG_FILE=\"pu_config.h\" -I$here/../core -I$top/base/applications/pawbackup/core/zstd_user -I$top/sdk/include/reactos/libs -I$zstd"
ls "$tls"/{bignum,ecp,ecp_curves,ecdsa,asn1parse,asn1write,sha256,platform_util}.c "$zstd"/*.c "$zstd"/../xxhash.c 2>/dev/null > sources ||
    ls "$tls"/bignum.c "$tls"/ecp.c "$tls"/ecp_curves.c "$tls"/ecdsa.c "$tls"/asn1parse.c "$tls"/asn1write.c "$tls"/sha256.c "$tls"/platform_util.c "$zstd"/*.c "$zstd"/../xxhash.c > sources
xargs -P4 -n4 gcc -O2 $flags -c < sources; ar rcs borrowed.a ./*.o
gcc -O1 -fsanitize=address,undefined $flags -Wall -o test "$here"/core_test.c "$here"/../core/*.c borrowed.a
ASAN_OPTIONS=detect_leaks=0 ./test "$(python3 "$tool" show test.pem)" update/update.txt update/pawos-0.2.list update/pawos-0.2.pack
