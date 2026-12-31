#!/bin/bash
# wrun.sh PNG SECS exe args : run a test under Wine on the virtual screen :9
o=$1; s=$2; shift 2; cd /home/user/w3d/set
(sleep $((s-3)); DISPLAY=:9 import -window root $o)&
timeout $s env -i PATH=$PATH HOME=/home/user/w3d/wine DISPLAY=:9 WINEDEBUG=${WD:--all} WINEPREFIX=/home/user/w3d/wine/p WINEDLLOVERRIDES="winevulkan=;vulkan-1,d3d11,d3d12,d3d12core,dxgi=n,b" DXVK_HUD=fps,frametimes,devinfo VK_LOADER_DEBUG=$LD wine "$@" 2>&1 | tail -30; wait
