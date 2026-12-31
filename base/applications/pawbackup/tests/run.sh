#!/bin/sh
# Builds and runs the tests of the backup itself on Linux: sh tests/run.sh [folder for test files] [seed]
set -e
here=$(cd "$(dirname "$0")" && pwd); top=$here/../../../..; tls=$top/dll/3rdparty/mbedtls; zstd=$top/drivers/filesystems/btrfs/zstd
out=${OUT:-/tmp/pawbackup-tests}; mkdir -p "$out"; cd "$out"
flags="-g -maes -mpclmul -w -DMBEDTLS_CONFIG_FILE=\"crypt_config.h\" -I$here/../core -I$here/../core/zstd_user -I$top/sdk/include/reactos/libs -I$zstd"
# the borrowed parts only once, without the extra checks
[ -f borrowed.a ] || { ls "$tls"/aes.c "$tls"/aesni.c "$tls"/gcm.c "$tls"/sha256.c "$tls"/cipher.c "$tls"/cipher_wrap.c "$tls"/platform_util.c "$zstd"/*.c "$zstd"/../xxhash.c |
    xargs -P4 -n4 gcc -O2 $flags -c; ar rcs borrowed.a ./*.o; }
gcc -O1 -fsanitize=address,undefined $flags -Wall -o test "$here"/core_test.c "$here"/os_posix.c "$here"/../core/*.c borrowed.a
# five parts at the same time: the basics, and the plug pulled during a save, a clean, new keys and on a full disk
dir=${1:-/tmp/pbtest}; seed=${2:-1}; bad=0; all=
for part in b 0 1 2 3; do ./test "$dir-$part" "$seed" $part > part$part.log 2>&1 & all="$all $!"; done
for pid in $all; do wait "$pid" || bad=1; done
cat part?.log; exit $bad
