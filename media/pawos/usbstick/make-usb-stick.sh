#!/bin/bash
# Makes a picture of a USB stick that starts PawOS on a PC with UEFI.
#   make-usb-stick.sh BUILD-FOLDER OUTPUT.img
# Needs a finished "ninja bootcd", and mtools, dosfstools and sfdisk.
set -euo pipefail
B=$(realpath "$1"); OUT=$(realpath -m "$2"); HERE=$(dirname "$(realpath "$0")"); SRC=$(realpath "$HERE/../../..")
W=$(mktemp -d -p "$(dirname "$OUT")"); trap 'rm -rf "$W"' EXIT

mkdir "$W/hives"
"$B/host-tools/bin/mkhive" -h:SYSTEM,SOFTWARE,DEFAULT,SAM,SECURITY -d:"$W/hives" "$B/boot/bootdata/registry.inf" \
    "$SRC/boot/bootdata/"{livecd,caroots,hiveinst}.inf "$HERE/usbstick.inf"

python3 - "$B/boot/livecd.Debug.lst" "$HERE/internal-drives.txt" "$W" <<'P'
import os, sys
lst, drop, w = sys.argv[1:]
drop = {l.strip().lower() for l in open(drop) if l.strip()}
root = w + '/files'; os.mkdir(root); names = {'': root}
def folder(path):                       # FAT doesn't tell Reactos from reactos
    low = path.lower()
    if low not in names:
        up, _, last = path.rpartition('/')
        names[low] = folder(up) + '/' + last
        os.makedirs(names[low], exist_ok=True)
    return names[low]
gone = []
for line in open(lst):
    dst, eq, src = line.rstrip('\n').partition('=')
    if not eq: continue
    dst = dst.strip('/')
    if os.path.isdir(src): folder(dst); continue
    up, _, name = dst.rpartition('/')
    if name.lower() in drop: gone.append(name); continue
    if up.lower() == 'reactos/system32/config' and os.path.exists(w + '/hives/' + name.upper()):
        src = w + '/hives/' + name.upper()
    elif up.lower() == 'reactos/system32/config' and os.path.exists(w + '/hives/' + name):
        src = w + '/hives/' + name
    to = folder(up) + '/' + name
    if up.lower() == 'reactos/inf' and name.lower() in ('scsi.inf', 'hdc.inf'):
        # Setup wants these lists of drive controllers. Give it empty ones.
        raw = open(src, 'rb').read(); enc = 'utf-16' if raw[:2] == b'\xff\xfe' else 'latin-1'
        out, skip = [], False
        for l in raw.decode(enc).splitlines():
            if l.startswith('['): skip = l.lower().startswith('[manufacturer]')
            if not skip or l.startswith('['): out.append(l)
        src = w + '/' + name.lower()
        open(src, 'w', encoding=enc, newline='\r\n').write('\n'.join(out) + '\n')
    if os.path.lexists(to): os.unlink(to)
    os.symlink(src, to)
print('Left off the stick:', ' '.join(sorted(gone)))
P
mkdir -p "$W/files/EFI/BOOT"
ln -s "$B/boot/freeldr/freeldr/uefildr.efi" "$W/files/EFI/BOOT/BOOTX64.EFI"
cp "$HERE/freeldr.ini" "$W/files/freeldr.ini"

MB=$(( $(du -smL "$W/files" | cut -f1) * 5 / 4 + 400 ))
rm -f "$OUT"; truncate -s $((MB + 1))M "$OUT"
printf 'label: dos\nlabel-id: 0x50415753\nstart=2048, type=c, bootable\n' | sfdisk -q "$OUT"
mkfs.fat -F 32 -n PAWOS --offset 2048 "$OUT" $((MB * 1024)) >/dev/null
( cd "$W/files"; MTOOLS_SKIP_CHECK=1 mcopy -i "$OUT@@1M" -s -Q -b ./* :: )
echo "Done: $OUT, $MB MB"
