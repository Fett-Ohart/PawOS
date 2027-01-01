#!/bin/bash
# build.sh LIBDRM-SOURCE OUT : libdrm (generic part and amdgpu) plus pawdrm as one static library, with the .pc files Mesa looks for
# CROSS=i686-w64-mingw32 in front builds it for 32-bit programs
set -e
D=$(cd "$(dirname "$0")" && pwd); S=$(cd "$1" && pwd); mkdir -p "$2/o"; O=$(cd "$2" && pwd)
python3 "$S/gen_table_fourcc.py" "$S/include/drm/drm_fourcc.h" "$O/generated_static_table_fourcc.h"
X=${CROSS:-x86_64-w64-mingw32}
CC="$X-gcc-posix -O2 -w -D__USE_MINGW_ANSI_STDIO=1 -D_GNU_SOURCE -DHAVE_LIBDRM_ATOMIC_PRIMITIVES=1 -I$D/include -I$S -I$S/include/drm -I$S/amdgpu -I$O"
# pawdrm has its own version of these
for f in GetDevice GetDevice2 GetDevices GetDevices2 GetDeviceFromDevId FreeDevice FreeDevices GetNodeTypeFromFd GetPrimaryDeviceNameFromFd GetRenderDeviceNameFromFd GetDeviceNameFromFd2; do R="$R -Ddrm$f=unused_drm$f"; done
for f in "$S"/amdgpu/*.c; do $CC -include pawdrm-compat.h '-DAMDGPU_ASIC_ID_TABLE="amdgpu.ids"' -c "$f" -o "$O/o/$(basename "$f" .c).o"; done
$CC -include pawdrm-compat.h $R -c "$S/xf86drm.c" -o "$O/o/xf86drm.o"
for f in xf86drmHash xf86drmRandom; do $CC -c "$S/$f.c" -o "$O/o/$f.o"; done
${CC/-w /-Wall } -c "$D/pawdrm.c" -o "$O/o/pawdrm.o"
rm -f "$O/libdrm.a"; $X-ar rcs "$O/libdrm.a" "$O"/o/*.o
V=$(sed -n "s/^ *version : '\([0-9.]*\)',/\1/p" "$S/meson.build" | head -1)
for n in libdrm libdrm_amdgpu; do printf 'Name: %s\nDescription: libdrm for PawOS\nVersion: %s\nLibs: %s/libdrm.a -Wl,--wrap=open,--wrap=close,--wrap=dup\nCflags: -I%s/include -I%s -I%s/include/drm -I%s/amdgpu\n' $n $V "$O" "$D" "$S" "$S" "$S" > "$O/$n.pc"; done
echo "libdrm $V for PawOS: $O"
# With Mesa's source as third argument also the pretend card, for tests only: OUT/pretend/libdrm.a
if [ -n "$3" ]; then
  M=$(cd "$3" && pwd); mkdir -p "$O/pretend"; cp "$O/libdrm.a" "$O/pretend/"
  $CC -DPAWDRM_PRETEND -c "$D/pawdrm.c" -o "$O/pretend/pawdrm.o"
  for f in "$D/pretend.c" "$M/src/amd/common/amdgpu_devices.c"; do $CC -I"$M/include" -I"$M/src/amd" -I"$M/src" -c "$f" -o "$O/pretend/$(basename "$f" .c).o"; done
  $X-ar rcs "$O/pretend/libdrm.a" "$O"/pretend/*.o
fi
for v in "" pretend/; do [ -f "$O/${v}libdrm.a" ] && ${CC/-w /-Wall } -static -s "$D/amdcheck.c" "$O/${v}libdrm.a" -Wl,--wrap=open,--wrap=close,--wrap=dup -o "$O/${v}amdcheck.exe"; done
