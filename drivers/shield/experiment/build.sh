#!/bin/bash
cd "$(dirname "$0")"; C="x86_64-w64-mingw32-gcc -O2 -Wall -Wno-unused-but-set-variable -ffreestanding -fno-builtin-memset -mgeneral-regs-only -fno-tree-loop-distribute-patterns -fno-stack-protector -fno-asynchronous-unwind-tables -I/usr/share/mingw-w64/include/ddk -nostdlib -Wl,--subsystem,native -Wl,-e,DriverEntry -Wl,--image-base,0x10000 -Wl,--dynamicbase -shared -s"
mkdir -p ../cd; $C -o ../cd/shield.sys shield.c asm.S -lntoskrnl -lhal && $C -o ../cd/nasty.sys nasty.c -lntoskrnl -lhal
printf 'reg add HKLM\\SYSTEM\\CurrentControlSet\\Services\\PawGuard\\Parameters /v DriverCheck /t REG_DWORD /d 0 /f\r\nsc create nasty binPath= %%~dp0nasty.sys type= kernel start= demand\r\nsc create shield binPath= %%~dp0shield.sys type= kernel start= demand\r\nnet start nasty\r\nnet start shield\r\nnet start nasty\r\n' > ../cd/go.cmd
genisoimage -quiet -J -r -V SHIELD -o ../tools.iso ../cd
