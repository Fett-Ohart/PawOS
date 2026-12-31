#!/bin/bash
# Builds pawclam.exe, Paw Guard's ClamAV engine, and pawfresh.exe, which fetches its signatures.
# Each is one file without any foreign DLL.
#   build.sh <empty work folder>
# Needs: git, curl, zstd, cmake, ninja, clang (libclang), rust with the x86_64-pc-windows-gnu
# target and Ubuntu's gcc-mingw-w64-x86-64 / g++-mingw-w64-x86-64. No unrar: its licence isn't free.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mkdir -p "$1" && cd "$1" && pwd)
CLAMAV=1.5.4
JSONC=0.18
CURL=8.24.0
CURL_SHA256=fc2186817a3966cc99567da5d7284bcd5ed0538d654a634f666ebeeeebe4b174
MSYS=https://repo.msys2.org/mingw/mingw64
PACKAGES="bzip2-1.0.8-4 libiconv-1.19.1-1 libxml2-2.15.4-3 openssl-4.1.1-3 pcre2-10.50-2
          winpthreads-14.0.0.r861.g1ab7bf398-1 xz-5.8.5-1 zlib-1.4-4"
CC=x86_64-w64-mingw32-gcc
DEP=$WORK/dep/mingw64
cd "$WORK"

mkdir -p dep case inc
for p in $PACKAGES; do
    curl -fsSL "$MSYS/mingw-w64-x86_64-$p-any.pkg.tar.zst" | tar --zstd -xf - -C dep mingw64
done
# Only the static libraries may be found
rm -f "$DEP"/lib/libssl.dll.a "$DEP"/lib/libcrypto.dll.a
curl -fsSL "https://s3.amazonaws.com/json-c_releases/releases/json-c-$JSONC.tar.gz" | tar xzf -
git clone -q --depth 1 -b "clamav-$CLAMAV" https://github.com/Cisco-Talos/clamav.git
git -C clamav apply "$HERE/clamav-mingw.patch"

# ClamAV writes <Windows.h>, the headers are called windows.h
SYS=$(dirname "$(echo '#include <windows.h>' | $CC -M -E - | tr ' ' '\n' | grep -m1 '/windows\.h$')")
grep -rhoE '#\s*include\s*<[A-Za-z0-9_.]*[A-Z][A-Za-z0-9_.]*>' clamav --include=*.c --include=*.h --include=*.in |
    grep -oE '<.*>' | tr -d '<>' | sort -u | while read -r h; do
    l=$(echo "$h" | tr A-Z a-z)
    if [ ! -e "$SYS/$h" ] && [ -e "$SYS/$l" ]; then ln -sf "$SYS/$l" "case/$h"; fi
done

cat > toolchain.cmake <<END
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER $CC)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++)
set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)
set(CMAKE_FIND_ROOT_PATH $DEP)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
END
COMMON="-G Ninja -DCMAKE_TOOLCHAIN_FILE=$WORK/toolchain.cmake -DCMAKE_BUILD_TYPE=Release"
cmake -S json-c-$JSONC -B json $COMMON -DCMAKE_INSTALL_PREFIX="$DEP" -DBUILD_SHARED_LIBS=OFF \
    -DBUILD_TESTING=OFF -DBUILD_APPS=OFF -DDISABLE_WERROR=ON -DCMAKE_POLICY_VERSION_MINIMUM=3.5
ninja -C json install

export LIBCLANG_PATH=${LIBCLANG_PATH:-$(ls -d /usr/lib/llvm-*/lib | tail -1)}
export BINDGEN_EXTRA_CLANG_ARGS="--target=x86_64-w64-mingw32 -I$SYS"
export X86_64_PC_WINDOWS_GNU_OPENSSL_DIR=$DEP OPENSSL_STATIC=1 OPENSSL_LIBS=ssl:crypto
FLAGS="-I$WORK/case -w -Werror=implicit-function-declaration -D_WIN32_WINNT=0x0601 -D__USE_MINGW_ANSI_STDIO=1 -DLIBXML_STATIC -DLZMA_API_STATIC -DPCRE2_STATIC"
cmake -S clamav -B build $COMMON -DCMAKE_C_FLAGS="$FLAGS" -DCMAKE_CXX_FLAGS="$FLAGS" \
    -DENABLE_LIBCLAMAV_ONLY=ON -DENABLE_UNRAR=OFF -DENABLE_TESTS=OFF -DENABLE_EXAMPLES=OFF \
    -DENABLE_STATIC_LIB=ON -DENABLE_SHARED_LIB=OFF -DBYTECODE_RUNTIME=interpreter \
    -DRUST_COMPILER_TARGET=x86_64-pc-windows-gnu -DHAVE_STAT64=OFF \
    -DPThreadW32_LIBRARY="$DEP/lib/libpthread.a" -Dtest_run_result=0 -Dtest_run_result__TRYRUN_OUTPUT=
ninja -C build

# The source folder has an msxml.h of its own, so only ClamAV's public headers are shown
cp clamav/libclamav/clamav.h build/clamav-types.h build/clamav-version.h inc/
$CC -O2 -Wall -Iinc -I"$DEP/include" -c "$HERE/pawclam.c" -o pawclam.o
$CC -O2 -c "$HERE/stat64.c" -o stat64.o
x86_64-w64-mingw32-g++ -s -static pawclam.o stat64.o -Wl,--start-group \
    build/libclamav/libclamav_static.a build/libclammspack/libclammspack_static.a \
    build/win32/compat/libwin32_compat.a build/x86_64-pc-windows-gnu/release/libclamav_rust.a \
    -L"$DEP/lib" -ljson-c -lxml2 -lpcre2-8 -lssl -lcrypto -lz -lbz2 -llzma -liconv -lpthread \
    -lcrypt32 -lws2_32 -lwsock32 -lbcrypt -ldnsapi -luserenv -lntdll -ladvapi32 -luser32 \
    -lsynchronization -Wl,--end-group -o pawclam.exe

# The updater: ClamAV's own library, with a curl that can only do HTTP
curl -fsSLo curl.tar.xz "https://curl.se/download/curl-$CURL.tar.xz"
echo "$CURL_SHA256  curl.tar.xz" | sha256sum -c -
tar xJf curl.tar.xz
cmake -S curl-$CURL -B curlbuild $COMMON -DCMAKE_INSTALL_PREFIX="$DEP" -DBUILD_SHARED_LIBS=OFF \
    -DBUILD_STATIC_LIBS=ON -DBUILD_CURL_EXE=OFF -DBUILD_TESTING=OFF -DCURL_USE_OPENSSL=ON -DHTTP_ONLY=ON \
    -DCURL_DISABLE_LDAP=ON -DCURL_DISABLE_LDAPS=ON -DCURL_USE_LIBPSL=OFF -DCURL_USE_LIBSSH2=OFF \
    -DUSE_LIBIDN2=OFF -DUSE_NGHTTP2=OFF -DCURL_BROTLI=OFF -DCURL_ZSTD=OFF
ninja -C curlbuild install
mkdir -p fresh
FRESH="-O2 $FLAGS -DWIN32_LEAN_AND_MEAN -DCURL_STATICLIB -DHAVE_CONFIG_H -Ibuild -Ibuild/libclamav -Iclamav/common
       -Iclamav/libfreshclam -Iclamav/libclamav -Iclamav -Iclamav/win32/compat -Iclamav/libclamunrar_iface
       -I$DEP/include -I$DEP/include/json-c -I$DEP/include/libxml2"
for f in clamav/libfreshclam/{libfreshclam,libfreshclam_internal,dns}.c "$HERE/pawfresh.c" \
         clamav/common/{cert_util,misc,output,tar,optparser,getopt,actions,clamdcom,win/cert_util_win}.c; do
    $CC $FRESH -c "$f" -o "fresh/$(basename "$f" .c).o"
done
x86_64-w64-mingw32-g++ -s -static fresh/*.o stat64.o -Wl,--start-group \
    build/libclamav/libclamav_static.a build/libclammspack/libclammspack_static.a \
    build/win32/compat/libwin32_compat.a build/x86_64-pc-windows-gnu/release/libclamav_rust.a \
    -L"$DEP/lib" -lcurl -ljson-c -lxml2 -lpcre2-8 -lssl -lcrypto -lz -lbz2 -llzma -liconv -lpthread \
    -lcrypt32 -lws2_32 -lwsock32 -lbcrypt -ldnsapi -luserenv -lntdll -ladvapi32 -luser32 -lpsapi \
    -liphlpapi -lsecur32 -lsynchronization -Wl,--end-group -o pawfresh.exe

# ClamAV won't start without the certificate its official signature files are signed with
rm -rf certs && cp -r clamav/certs certs && rm -f certs/CMakeLists.txt
echo "Done: put $WORK/pawclam.exe, $WORK/pawfresh.exe and $WORK/certs beside each other"
