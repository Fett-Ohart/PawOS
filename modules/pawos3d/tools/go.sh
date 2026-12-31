#!/bin/bash
# go.sh BASE VM : copy disk BASE, put the freshly built modules in, start it as VM
cd /home/user/w3d; mkdir -p vm/$2; [ -f vm/$2/pid ] && kill $(cat vm/$2/pid) 2>/dev/null; sleep 1
qemu-img convert -O raw vm/$1/hd.qcow2 vm/$2/hd.raw; ./inject.sh vm/$2/hd.raw >/dev/null; qemu-img convert -O qcow2 vm/$2/hd.raw vm/$2/hd.qcow2; rm /home/user/w3d/vm/$2/hd.raw
./hd.sh $2 c clean/PawOS.iso steam8.iso; timeout 100 python3 desk.py $2
