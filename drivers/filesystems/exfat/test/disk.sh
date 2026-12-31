#!/bin/bash
# Formatting and checking: disk.sh WORKDIR. First let run.sh leave its images there.
here=$(cd "$(dirname "$0")" && pwd); W=${1:?which folder?}
gcc -g -O1 -fsanitize=address,undefined -Wall -Wextra -Wno-unused-parameter -o "$W/d" "$here"/disk_test.c "$here"/../../../../sdk/lib/fslib/exfatlib/{format,check,upcase}.c || exit 1
export ASAN_OPTIONS=detect_leaks=0
for sz in 1M 3M 7M 40M 64M 256M 257M 1G 16G 32G 33G 64G 512G 2T 3000G; do for se in 512 4096; do for cl in 0 4096 131072; do
  i="$W/fmt.img"; : > "$i"; truncate -s $sz "$i"
  "$W/d" format "$i" $se $cl "Paw stick" >"$W/fmt.log" || { echo "$sz $se $cl: $(cat "$W/fmt.log")"; continue; }
  if [ $se = 512 ]; then fsck.exfat -n "$i" >"$W/fmt.fsck" 2>&1 || { echo "FAIL fsck $sz $cl"; tail -3 "$W/fmt.fsck"; }
     exfatlabel "$i" 2>/dev/null | grep -q "Paw stick" || echo "FAIL label $sz $cl"; fi
  "$W/d" check "$i" no $se >"$W/fmt.log" || { echo "FAIL check $sz $se $cl"; cat "$W/fmt.log"; }
done; done; done
export W
one() {
  i=$1; b=${i##*/}; cp "$i" "$W/fix.$b"
  "$W/d" check "$W/fix.$b" fix >"$W/fix.$b.1"
  if "$W/d" check "$W/fix.$b" >"$W/fix.$b.2" && fsck.exfat -n "$W/fix.$b" >"$W/fix.$b.3" 2>&1; then
    grep -q "fixed 0 " "$W/fix.$b.1" && echo fine || echo repaired
  else echo "FAIL $b $(cat "$W/fix.$b.1" "$W/fix.$b.2"; tail -3 "$W/fix.$b.3")"; fi
}
export -f one
ls "$W"/*.out "$W"/*.out.cut* | grep -v /fix | xargs -P 4 -I{} bash -c 'one {}' | sort | uniq -c
