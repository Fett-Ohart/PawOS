#!/bin/bash
# build-radv.sh MESA LIBDRM OUT : AMD's Vulkan driver for PawOS (vulkan_radeon.dll), as in the GameKit.
# MESA = unpacked mesa-26.3.2, LIBDRM = unpacked libdrm-2.4.133. Needs meson, ninja, mako, glslang, mingw-w64 with posix threads.
set -e
P=$(cd "$(dirname "$0")/.." && pwd); M=$(cd "$1" && pwd); D=$(cd "$2" && pwd); mkdir -p "$3"; O=$(cd "$3" && pwd)
cd "$M"; [ -f .pawos ] || { patch -p1 < "$P/patches/mesa-win32-rgba.patch"; patch -p1 < "$P/patches/mesa-radv-pawos.patch"; touch .pawos; }
"$P/pawdrm/build.sh" "$D" "$O/drm" "$M"
cat > "$O/cross.ini" <<X
[binaries]
c = 'x86_64-w64-mingw32-gcc-posix'
cpp = 'x86_64-w64-mingw32-g++-posix'
ar = 'x86_64-w64-mingw32-ar'
strip = 'x86_64-w64-mingw32-strip'
windres = 'x86_64-w64-mingw32-windres'
pkg-config = 'pkg-config'
[host_machine]
system = 'windows'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
X
export PKG_CONFIG_LIBDIR="$O/drm"
meson setup "$O/radv" . --cross-file "$O/cross.ini" -Damd-pawos=true -Ddefault_library=static -Dvulkan-drivers=amd -Dgallium-drivers= -Dllvm=disabled -Dplatforms=windows -Dbuildtype=release -Dopengl=false -Dzstd=disabled -Degl=disabled -Dgles1=disabled -Dgles2=disabled -Dvideo-codecs= -Dc_link_args="-static -s" -Dcpp_link_args="-static -s"
ninja -C "$O/radv" src/amd/vulkan/vulkan_radeon.dll
# the same driver with the pretend chip, for tests in a virtual machine only
cd "$O/radv"; C=$(ninja -t commands src/amd/vulkan/vulkan_radeon.dll | tail -1)
echo "$C" | sed "s#$O/drm/libdrm.a#$O/drm/pretend/libdrm.a#g; s#-o src/amd/vulkan/vulkan_radeon.dll#-o $O/radvtest.dll#; s#--out-implib=[^ ]*#--out-implib=$O/unused.a#" | bash
cp src/amd/vulkan/vulkan_radeon.dll "$O/"; ls -la "$O"/*.dll
