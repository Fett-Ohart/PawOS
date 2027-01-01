#!/bin/bash
# build-nvk.sh PAWOS3D PAWOS3D-INTEL MESA LIBDRM OUT : the open Vulkan driver for NVIDIA cards, for PawOS (vulkan_nouveau.dll)
# PAWOS3D, PAWOS3D-INTEL = PawOS's folders in modules, MESA = unpacked mesa-26.3.2, LIBDRM = unpacked libdrm-2.4.133.
# BITS=32 in front builds the one for 32-bit programs; give it an OUT of its own.
# HOST = another OUT (of build-anv.sh too) whose two translators may be used again.
# Needs what build-anv.sh needs, and Rust for its shader compiler: rustc with the target x86_64-pc-windows-gnu (i686-pc-windows-gnu for 32 bits), bindgen, cbindgen.
set -e
N=$(cd "$(dirname "$0")/.." && pwd); P=$(cd "$1" && pwd); I=$(cd "$2" && pwd); M=$(cd "$3" && pwd); D=$(cd "$4" && pwd); mkdir -p "$5"; O=$(cd "$5" && pwd)
case ${BITS:-64} in 64) C=x86_64-w64-mingw32 A=x86_64 CPU=x86_64;; 32) C=i686-w64-mingw32 A=x86 CPU=i686;; esac
H=${HOST:-$O}/host; cd "$M"
[ -f .pawos ] || { patch -p1 < "$P/patches/mesa-win32-rgba.patch"; patch -p1 < "$P/patches/mesa-radv-pawos.patch"; touch .pawos; }
[ -f .pawos-intel ] || { patch -p1 < "$I/patches/mesa-anv-pawos.patch"; touch .pawos-intel; }
[ -f .pawos-nvidia ] || { patch -p1 < "$N/patches/mesa-nvk-pawos.patch"; touch .pawos-nvidia; }
CROSS=$C "$P/pawdrm/build.sh" "$D" "$O/drm" || [ -f "$O/drm/amdcheck.exe" ] # without the pretend AMD card its last line says 1

# the two tools that run on this computer
[ -f "$H/build.ninja" ] || meson setup "$H" . -Dmesa-clc=enabled -Dinstall-mesa-clc=true -Dinstall-precomp-compiler=true -Dllvm=enabled -Dvulkan-drivers= -Dgallium-drivers= -Dplatforms= -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dvideo-codecs= -Dbuildtype=release
ninja -C "$H" src/compiler/clc/mesa_clc src/compiler/spirv/vtn_bindgen2
mkdir -p "$O/bin"; ln -sf "$H/src/compiler/clc/mesa_clc" "$H/src/compiler/spirv/vtn_bindgen2" "$O/bin/"
export PATH="$O/bin:$PATH" PKG_CONFIG_LIBDIR="$O/drm"

cat > "$O/cross.ini" <<X
[binaries]
c = '$C-gcc-posix'
cpp = '$C-g++-posix'
ar = '$C-ar'
strip = '$C-strip'
windres = '$C-windres'
pkg-config = 'pkg-config'
rust = ['rustc', '--target', '$CPU-pc-windows-gnu']
[properties]
bindgen_clang_arguments = ['--target=$CPU-w64-windows-gnu', '-mno-ms-bitfields', '-I/usr/$C/include', '-D__USE_MINGW_ANSI_STDIO=1']
[host_machine]
system = 'windows'
cpu_family = '$A'
cpu = '$CPU'
endian = 'little'
X
F="-mno-ms-bitfields -I$I/include -include $I/include/pawanv-compat.h"
[ -f "$O/nvk/build.ninja" ] || meson setup "$O/nvk" . --cross-file "$O/cross.ini" -Dpawos=true "-Dc_args=$F" "-Dcpp_args=$F" -Ddefault_library=static -Dvulkan-drivers=nouveau -Dgallium-drivers= -Dllvm=disabled -Dmesa-clc=system -Dplatforms=windows -Dbuildtype=release -Dopengl=false -Dzstd=disabled -Degl=disabled -Dgles1=disabled -Dgles2=disabled -Dvideo-codecs= -Dc_link_args="-static -s" -Dcpp_link_args="-static -s"
ninja -C "$O/nvk" src/nouveau/vulkan/libvulkan_nouveau.dll
cp "$O/nvk/src/nouveau/vulkan/libvulkan_nouveau.dll" "$O/vulkan_nouveau.dll"
echo '{"ICD":{"api_version":"1.4.0","library_path":".\\vulkan_nouveau.dll"},"file_format_version":"1.0.0"}' > "$O/nouveau_icd.json"
ls -la "$O"/*.dll
