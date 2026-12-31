#!/bin/bash
# re.sh [VM] : copy of an installed PawOS (default VM d) with our new modules, started as VM e
cd /home/user/w3d; [ -f vm/e/pid ] && kill $(cat vm/e/pid) 2>/dev/null; sleep 1
s=${1:-d}; qemu-img convert -O raw vm/$s/hd.qcow2 vm/e/hd.raw; ./inject.sh vm/e/hd.raw; qemu-img convert -O qcow2 vm/e/hd.raw vm/e/hd.qcow2; rm /home/user/w3d/vm/e/hd.raw
./hd.sh e c clean/PawOS.iso steam7.iso; timeout 260 python3 desk.py e
