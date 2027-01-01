#!/bin/bash
# build32.sh VULKAN-HEADERS OUT : the cubes for 32-bit programs (vkcube32, d3d9cube, d3d11cube32, d3d12cube32)
set -e; H=$(cd "$1" && pwd); mkdir -p "$2"; O=$(cd "$2" && pwd); cd "$(dirname "$0")"; X=i686-w64-mingw32; C="$X-gcc -O2 -w -I. -I$H"
$C -c vkcube.c -o "$O/vk.o"; { echo "LIBRARY vulkan-1.dll"; echo EXPORTS; $X-nm "$O/vk.o" | sed -n 's/^ *U _\(vk.*\)/\1/p'; } > "$O/vk.def"; $X-dlltool -k -d "$O/vk.def" -l "$O/libvk.a"
$C -s -static "$O/vk.o" "$O/libvk.a" -lgdi32 -o "$O/vkcube32.exe"; $C -s -static d3d9cube.c -o "$O/d3d9cube.exe" -ld3d9 -lgdi32
$C -s -static d3d11cube.c -o "$O/d3d11cube32.exe" -ld3d11 -ldxgi; $C -s -static d3d12cube.c -o "$O/d3d12cube32.exe" -ld3d12 -ldxgi; rm "$O"/{vk.o,vk.def,libvk.a}
