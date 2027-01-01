#!/bin/bash
# Makes a picture of a USB stick that starts PawOS on a PC with UEFI.
#   make-usb-stick.sh BUILD-FOLDER OUTPUT.img             starts PawOS from the stick, and can install it
#   make-usb-stick.sh --try-only BUILD-FOLDER OUTPUT.img  only starts it: no driver for the PC's own drives
# Before BUILD-FOLDER, if wanted:
#   --room MB      this much more free space, for example 2500 for Claude Code (media/pawos/CLAUDE-CODE.md)
#   --add FOLDER   copies what is in FOLDER onto the stick, too
# Needs a finished "ninja bootcd", and mtools, dosfstools and sfdisk.
set -euo pipefail
LIST=bootcd DROP=/dev/null EXTRA=()
ROOM=400 ADD=
while :; do case $1 in
    --try-only) TRY=1; LIST=livecd; shift;;
    --room) ROOM=$((400 + $2)); shift 2;;
    --add) ADD=$(realpath "$2"); shift 2;;
    *) break;;
esac; done
B=$(realpath "$1"); OUT=$(realpath -m "$2"); HERE=$(dirname "$(realpath "$0")"); SRC=$(realpath "$HERE/../../..")
[ "${TRY:-}" ] && { DROP=$HERE/internal-drives.txt; EXTRA=("$HERE/try-only.inf"); }
W=$(mktemp -d -p "$(dirname "$OUT")"); trap 'rm -rf "$W"' EXIT

mkdir "$W/hives"
"$B/host-tools/bin/mkhive" -h:SYSTEM,SOFTWARE,DEFAULT,SAM,SECURITY -d:"$W/hives" "$B/boot/bootdata/registry.inf" \
    "$SRC/boot/bootdata/"{livecd,caroots,hiveinst}.inf "$HERE/usbstick.inf" "${EXTRA[@]}"

python3 - "$B/boot/$LIST.Debug.lst" "$DROP" "$W" <<'P'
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
    if not eq or dst.lower().startswith('efi/') or dst.lower() == '/autorun.inf': continue
    dst = dst.strip('/')
    if os.path.isdir(src): folder(dst); continue
    up, _, name = dst.rpartition('/')
    if name.lower() in drop: gone.append(name); continue
    if up.lower() == 'reactos/system32/config' and os.path.exists(w + '/hives/' + name.upper()):
        src = w + '/hives/' + name.upper()
    elif up.lower() == 'reactos/system32/config' and os.path.exists(w + '/hives/' + name):
        src = w + '/hives/' + name
    to = folder(up) + '/' + name
    if up.lower() == 'reactos/inf' and drop and name.lower() in ('scsi.inf', 'hdc.inf'):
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
ln -sf "$B/boot/freeldr/freeldr/uefildr.efi" "$W/files/EFI/BOOT/BOOTX64.EFI"
cp --remove-destination "$HERE/freeldr.ini" "$W/files/freeldr.ini"
# The start log is reactos/debug.log. It must never be \Device\Harddisk0\...: that can be the PC's own drive.
# "Test this PC" knows the stick by a pawos.log in its root, and saves its report next to it.
printf 'The start log of this stick is in the folder reactos, in the file debug.log.\r\n' > "$W/files/pawos.log"

# For drivers PawOS doesn't have (media/pawos/WINDOWS-DRIVERS.md, "Giving Setup a driver")
mkdir -p "$W/files/Drivers" "$W/files/Extra Files"
cat > "$W/files/Drivers/READ ME.txt" <<'T'
Does PawOS not know your drive or another part of your PC?

1. Download its driver for Windows 10, 64-bit. If it's a setup program, unpack it first.
2. Copy the folder with the .inf and .sys files in here.
3. Start the PC from this stick. PawOS uses the driver right away and installs it.

Only put drivers in here that come from the maker of your PC or of the part.
T
cat > "$W/files/Extra Files/READ ME.txt" <<'T'
Everything you put in here is copied to drive C: when PawOS is installed. Folders stay as they are.
T
sed -i 's/$/\r/' "$W/files/Drivers/READ ME.txt" "$W/files/Extra Files/READ ME.txt"

[ "$ADD" ] && cp -r --remove-destination "$ADD/." "$W/files/"

MB=$(( $(du -smL "$W/files" | cut -f1) * 5 / 4 + ROOM ))
rm -f "$OUT"; truncate -s $((MB + 1))M "$OUT"
printf 'label: dos\nlabel-id: 0x50415753\nstart=2048, type=c, bootable\n' | sfdisk -q "$OUT"
mkfs.fat -F 32 -n PAWOS --offset 2048 "$OUT" $((MB * 1024)) >/dev/null
( cd "$W/files"; MTOOLS_SKIP_CHECK=1 mcopy -i "$OUT@@1M" -s -Q -b ./* :: )
echo "Done: $OUT, $MB MB"
