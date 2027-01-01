#!/bin/bash
# build.sh OUTFOLDER: the Shield with its voice on, and the pretend rootkit, as a small CD
cd "$(dirname "$0")"; o=$1; mkdir -p $o/cd
C="x86_64-w64-mingw32-gcc -O2 -Wall -DSHIELD_TEST $X -ffreestanding -mgeneral-regs-only -fno-tree-loop-distribute-patterns -fno-stack-protector -fno-asynchronous-unwind-tables -I../../../sdk/include/reactos -isystem /usr/share/mingw-w64/include/ddk -nostdlib -Wl,--subsystem,native -Wl,-e,DriverEntry -Wl,--image-base,0x10000 -Wl,--dynamicbase -shared -s"
$C -o $o/cd/shield.sys ../shield.c ../asm.S -lntoskrnl -lhal && $C -o $o/cd/nasty.sys nasty.c -lntoskrnl -lhal &&
$C -DLATER -o $o/nasty-later.sys nasty.c -lntoskrnl -lhal || exit 1
cp go.cmd $o/cd/; genisoimage -quiet -J -r -V SHIELD -o $o/tools.iso $o/cd
