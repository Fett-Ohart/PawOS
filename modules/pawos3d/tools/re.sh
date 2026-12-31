#!/bin/bash
# re.sh : fresh copy of the installed PawOS (VM d) with our new modules, started as VM e
cd /home/user/w3d; [ -f vm/e/pid ] && kill $(cat vm/e/pid) 2>/dev/null; sleep 1
qemu-img convert -O raw vm/d/hd.qcow2 vm/e/hd.raw; ./inject.sh vm/e/hd.raw; qemu-img convert -O qcow2 vm/e/hd.raw vm/e/hd.qcow2; rm /home/user/w3d/vm/e/hd.raw
./hd.sh e c clean/PawOS.iso steam2.iso; timeout 260 python3 desk.py e
