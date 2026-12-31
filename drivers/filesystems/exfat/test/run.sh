#!/bin/bash
# Builds and runs the core's test here on the build machine. Needs gcc and exfatprogs.
# run.sh WORKDIR [first seed] [last seed]     (WORKDIR: an empty folder, it's left as it is)
here=$(cd "$(dirname "$0")" && pwd); W=${1:?which folder?}; export W
gcc -g -O1 -fsanitize=address,undefined -fno-sanitize=alignment -Wall -Wextra -Wno-unused -DEXFAT_USERTEST \
    -o "$W/t" "$here"/exfat_test.c "$here"/../core/*.c || exit 1
one() {
  s=$1
  case $((s%5)) in 0) sz=8M o="-c 4K";; 1) sz=16M o="-c 32K";; 2) sz=6M o="-c 512";; 3) sz=32M o="-c 128K";; 4) sz=12M o="-c 8K";; esac
  : > "$W/$s.img"; truncate -s $sz "$W/$s.img"
  mkfs.exfat $o "$W/$s.img" >"$W/$s.mk" 2>&1 || { echo "FAIL mkfs $o"; cat "$W/$s.mk"; return; }
  ASAN_OPTIONS=detect_leaks=0 "$W/t" "$W/$s.img" $s ${OPS:-3000} ${CUTS:-60} "$W/$s.out" >"$W/$s.log" 2>&1 || { echo "FAIL seed $s"; tail -25 "$W/$s.log"; return; }
  fsck.exfat -n "$W/$s.out" >"$W/$s.fsck" 2>&1 || { echo "FAIL fsck seed $s"; tail -8 "$W/$s.fsck"; }
  tail -1 "$W/$s.log"
}
export -f one
seq ${2:-1} ${3:-20} | xargs -P 4 -I{} bash -c 'one {}'
