#!/bin/bash
# build-anv.sh PAWOS3D MESA LIBDRM OUT : Intel's Vulkan driver for PawOS (vulkan_intel.dll)
# PAWOS3D = PawOS's folder modules/pawos3d, MESA = unpacked mesa-26.3.2, LIBDRM = unpacked libdrm-2.4.133.
# Needs what build-radv.sh needs, meson 1.5 or newer, and LLVM with clang, libclc and SPIR-V tools for the computer that builds:
# a part of the driver is written in OpenCL C and is translated once, while building. The driver itself has no LLVM.
set -e
I=$(cd "$(dirname "$0")/.." && pwd); P=$(cd "$1" && pwd); M=$(cd "$2" && pwd); D=$(cd "$3" && pwd); mkdir -p "$4"; O=$(cd "$4" && pwd)
cd "$M"
[ -f .pawos ] || { patch -p1 < "$P/patches/mesa-win32-rgba.patch"; patch -p1 < "$P/patches/mesa-radv-pawos.patch"; touch .pawos; }
[ -f .pawos-intel ] || { patch -p1 < "$I/patches/mesa-anv-pawos.patch"; touch .pawos-intel; }
grep -q 'size_t left, size' "$P/pawdrm/pawdrm.c" || { echo "pawdrm is too old for Intel, first: patch -p1 < $I/patches/pawdrm-for-intel.patch"; exit 1; }
"$P/pawdrm/build.sh" "$D" "$O/drm" || [ -f "$O/drm/amdcheck.exe" ] # without the pretend AMD card its last line says 1

# the two tools that run on this computer
[ -f "$O/host/build.ninja" ] || meson setup "$O/host" . -Dmesa-clc=enabled -Dinstall-mesa-clc=true -Dinstall-precomp-compiler=true -Dllvm=enabled -Dvulkan-drivers= -Dgallium-drivers= -Dplatforms= -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dvideo-codecs= -Dbuildtype=release
ninja -C "$O/host" src/compiler/clc/mesa_clc src/compiler/spirv/vtn_bindgen2
mkdir -p "$O/bin"; ln -sf "$O/host/src/compiler/clc/mesa_clc" "$O/host/src/compiler/spirv/vtn_bindgen2" "$O/bin/"
export PATH="$O/bin:$PATH" PKG_CONFIG_LIBDIR="$O/drm"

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
# Intel's shader compiler counts on Linux's way to pack bits into structures
F="-mno-ms-bitfields -I$I/include -include $I/include/pawanv-compat.h"
[ -f "$O/anv/build.ninja" ] || meson setup "$O/anv" . --cross-file "$O/cross.ini" -Dpawos=true "-Dc_args=$F" "-Dcpp_args=$F" -Ddefault_library=static -Dvulkan-drivers=intel -Dgallium-drivers= -Dllvm=disabled -Dmesa-clc=system -Dplatforms=windows -Dbuildtype=release -Dopengl=false -Dzstd=disabled -Degl=disabled -Dgles1=disabled -Dgles2=disabled -Dvideo-codecs= -Dintel-rt=disabled -Dc_link_args="-static -s" -Dcpp_link_args="-static -s"
ninja -C "$O/anv" src/intel/vulkan/libvulkan_intel.dll
cp "$O/anv/src/intel/vulkan/libvulkan_intel.dll" "$O/vulkan_intel.dll"
echo '{"ICD":{"api_version":"1.4.0","library_path":".\\vulkan_intel.dll"},"file_format_version":"1.0.0"}' > "$O/intel_icd.json"
ls -la "$O"/*.dll
