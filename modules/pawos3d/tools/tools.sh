#!/bin/bash
# tools.sh : pack the 3D set and the tests into the VM's second CD
cd /home/user/w3d; mkdir -p cd; cp -ru set/* cd/
cat > cd/go.cmd <<'C'
@echo off
set DXVK_HUD=fps,frametimes,devinfo
set DXVK_LOG_PATH=none
set VK_LOADER_DEBUG=error,warn
reg add HKLM\SOFTWARE\Khronos\Vulkan\Drivers /v D:\lvp_icd.json /t REG_DWORD /d 0 /f
d:
set VK_DRIVER_FILES=\lvp_icd.json
%*
C
sed 's/^set DXVK_HUD=.*/set DXVK_HUD=/' cd/go.cmd > cd/plain.cmd
sed -i 's/$/\r/' cd/go.cmd cd/plain.cmd; genisoimage -quiet -J -R -o tools.iso cd
