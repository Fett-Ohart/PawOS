#!/bin/bash
# boot.sh NAME ISO [extra qemu args] : start a PawOS VM
d=/home/user/w3d/vm/$1; i=$2; shift 2; mkdir -p $d; [ -f $d/pid ] && kill $(cat $d/pid) 2>/dev/null; sleep 1
[ -f $d/s.qcow2 ] || qemu-img create -q -f qcow2 $d/s.qcow2 12G
qemu-system-x86_64 -accel tcg,thread=multi,tb-size=1024 -cpu ${CPU:-max} -m 3072 -vga std -cdrom $i -boot d -drive if=ide,index=3,media=cdrom,file=${CD:-/home/user/w3d/tools.iso} \
 -drive if=none,id=s,file=$d/s.qcow2,format=qcow2 -nic user,model=e1000 -usb -device usb-tablet -serial file:$d/serial.log -monitor unix:$d/mon.sock,server,nowait -display none -pidfile $d/pid -daemonize "$@"
