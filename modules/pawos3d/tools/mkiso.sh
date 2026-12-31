#!/bin/bash
# mkiso.sh TREE ISO : make a bootable PawOS disc out of an unpacked one
t=$(realpath $1); o=$(realpath -m $2); s=/tmp/bootfiles.sort; printf '%s 3\n%s 2\n%s 1\n' loader/isoboot.bin loader/isobtrt.bin loader/efisys.bin > $s; cd $t
/home/user/w3d/out/host-tools/bin/mkisofs -quiet -o $o -iso-level 4 -publisher "ReactOS Project" -preparer "ReactOS Project" -volid ReactOS -volset ReactOS -eltorito-boot loader/isobtrt.bin -no-emul-boot -boot-load-size 4 -eltorito-alt-boot -eltorito-platform efi -eltorito-boot loader/efisys.bin -no-emul-boot -hide boot.catalog -sort $s -no-cache-inodes .
