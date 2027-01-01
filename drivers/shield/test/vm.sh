#!/bin/bash
# vm.sh NAME CPUS [qemu args]
cd ${W:-/home/user/sh}; d=${W:-/home/user/sh}/$1; c=$2; shift 2; mkdir -p $d; rm -f $d/mon.sock $d/serial.log
cp tools.iso $d/tools.iso
setsid nohup qemu-system-x86_64 -accel tcg,thread=multi -cpu qemu64,+svm,+npt -m 3072 -smp $c -drive file=next.iso,media=cdrom,if=ide,index=1,readonly=on -drive file=$d/tools.iso,media=cdrom,if=ide,index=2 -boot d -vga std -display none -serial file:$d/serial.log -monitor unix:$d/mon.sock,server,nowait -nic user,model=e1000 "$@" >$d/q.log 2>&1 &
python3 /mnt/project-files/pawos-tools/menu.py $d
