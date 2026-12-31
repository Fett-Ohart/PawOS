#!/bin/bash
# hd.sh NAME c|d ISO [CD2] [qemu args] : a PawOS VM with a 24 GB disk; d = start from the disc (Setup), c = from the disk
d=/home/user/w3d/vm/$1; b=$2; i=$3; t=${4:-/home/user/w3d/tools.iso}; shift 4; mkdir -p $d; [ -f $d/pid ] && kill $(cat $d/pid) 2>/dev/null; sleep 1
[ "$FMT" = raw ] || [ -f $d/hd.qcow2 ] || qemu-img create -q -f qcow2 $d/hd.qcow2 24G
qemu-system-x86_64 -accel tcg,thread=multi,tb-size=1024 -cpu ${CPU:-Nehalem} -m ${MEM:-3072} -vga std -drive if=ide,index=0,file=$d/hd.${FMT:-qcow2},format=${FMT:-qcow2} -drive if=ide,index=2,media=cdrom,file=$i -drive if=ide,index=3,media=cdrom,file=$t \
 -boot $b -nic user,model=e1000 -usb -device usb-tablet -serial file:$d/serial-$b.log -monitor unix:$d/mon.sock,server,nowait -display none -pidfile $d/pid -daemonize "$@"
