#!/bin/bash
# Builds pawrdp.exe, the engine of Remote Desktop, on Linux: OpenSSL and FreeRDP in one program that needs no other file.
# Needs: mingw-w64 (gcc 13 or newer), cmake, ninja, perl, and zlib for mingw (Ubuntu: libz-mingw-w64-dev).
# Usage: build.sh [work folder]. The result goes to engine/bin, which isn't in git; then run cmake for PawOS again.
set -e
here=$(cd "$(dirname "$0")" && pwd)
work=${1:-/tmp/pawrdp-build}
jobs=$(nproc)
triple=x86_64-w64-mingw32
ssl=openssl-3.5.10
rdp=freerdp-3.35.1
zlib=/usr/$triple/lib/libz.a

[ -f $zlib ] || { echo "zlib for mingw is missing: apt install libz-mingw-w64-dev"; exit 1; }
gcc=$(command -v $triple-gcc-win32 || command -v $triple-gcc)
gxx=$(command -v $triple-g++-win32 || command -v $triple-g++)
mkdir -p "$work" "$here/bin"
cd "$work"

get() # address, file, sha256
{
    [ -f "$2" ] || curl -fL --retry 4 -o "$2" "$1/$2"
    echo "$3  $2" | sha256sum -c -
}
get https://www.openssl.org/source $ssl.tar.gz 809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03
get https://pub.freerdp.com/releases $rdp.tar.xz 42de281b4f0b20885379922fedac1d9837ff929ba3b000178d29465ad518d214

if [ ! -f "$work/ssl/lib/libssl.a" ]; then
    rm -rf $ssl; tar xf $ssl.tar.gz
    (cd $ssl && ./Configure mingw64 no-shared no-tests no-apps no-docs no-asm no-engine no-legacy \
        --cross-compile-prefix=$triple- --prefix="$work/ssl" --libdir=lib >/dev/null &&
        make -s -j$jobs build_libs && make -s install_dev)
fi

rm -rf $rdp; tar xf $rdp.tar.xz
(cd $rdp && patch -p1 < "$here/freerdp-pawos.patch")
cp "$here/../res/mstsc.ico" $rdp/client/Windows/resource/FreeRDP.ico

cat > toolchain.cmake <<EOF
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR amd64)
set(CMAKE_C_COMPILER $gcc)
set(CMAKE_CXX_COMPILER $gxx)
set(CMAKE_RC_COMPILER $triple-windres)
set(CMAKE_FIND_ROOT_PATH $work/ssl /usr/$triple)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_WINDOWS_VERSION "WIN10")
add_compile_definitions(__STDC_NO_THREADS__ __STDC_NO_ATOMICS__)
EOF

# No H.264: PawOS has its own for videos, and a Windows PC falls back to RemoteFX and plain pictures.
# FreeRDP's own sign-in (NATIVE_SSPI off): PawOS's NTLM can't do it yet.
cmake -G Ninja -S $rdp -B build -DCMAKE_TOOLCHAIN_FILE="$work/toolchain.cmake" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=OFF -DCMAKE_EXE_LINKER_FLAGS="-static -static-libgcc" \
    -DCMAKE_C_STANDARD_LIBRARIES="-lcrypt32 -lkernel32 -luser32 -lgdi32 -lwinspool -lshell32 -lole32 -loleaut32 -luuid -lcomdlg32 -ladvapi32" \
    -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=OFF -DOPENSSL_USE_STATIC_LIBS=ON -DOPENSSL_ROOT_DIR="$work/ssl" \
    -DZLIB_LIBRARY=$zlib -DZLIB_LIBRARY_RELEASE=$zlib \
    -DWITH_SERVER=OFF -DWITH_SAMPLE=OFF -DWITH_CLIENT_SDL=OFF -DWITH_CLIENT_WINDOWS=ON -DWITH_WIN_CONSOLE=OFF \
    -DUSE_UNWIND=OFF -DWITH_SWSCALE=OFF -DWITH_FFMPEG=OFF -DWITH_OPENH264=OFF -DWITH_OPUS=OFF -DWITH_FDK_AAC=OFF \
    -DWITH_MANPAGES=OFF -DWITH_NATIVE_SSPI=OFF -DWITH_INTERNAL_RC4=ON -DWITH_INTERNAL_MD4=ON -DWITH_WINPR_TOOLS=OFF \
    -DCHANNEL_URBDRC=OFF -DWITH_JSON_DISABLED=ON -DWITH_WINDOWS_CERT_STORE=ON > cmake.log
ninja -C build -j$jobs > ninja.log || { grep -E "error|undefined" ninja.log | head -20; exit 1; }

$triple-strip -o "$here/bin/pawrdp.exe" build/client/Windows/cli/wfreerdp.exe
{
    echo "pawrdp.exe, the part of Remote Desktop that talks to the other PC, is made of these open programs."
    printf '\n==== FreeRDP 3.35.1, https://www.freerdp.com, changed for PawOS ====\n\n'; cat $rdp/LICENSE
    printf '\n==== OpenSSL 3.5.10, https://www.openssl.org ====\n\n'; cat $ssl/LICENSE.txt
    printf '\n==== zlib, https://zlib.net, (C) 1995-2024 Jean-loup Gailly and Mark Adler ====\n\n'; sed -n '/^Copyright notice/,$p' "$here/../../credits/projects/zlib.txt"
} > "$here/bin/pawrdp-licenses.txt"
ls -la "$here/bin"
