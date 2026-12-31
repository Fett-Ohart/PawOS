#!/bin/bash
# dav1d, the AV1 decoder. Run it in an empty folder, with meson and ninja there:
#   bash build-dav1d.sh DAV1D_SOURCE
# "asm" and "plain" are for take_dav1d.py, "inst" is what configure-ffmpeg.sh asks for (PKG_CONFIG_LIBDIR=.../inst/lib/pkgconfig).
set -e
cat > cross.ini <<'EOF'
[binaries]
c = 'x86_64-w64-mingw32-gcc'
ar = 'x86_64-w64-mingw32-ar'
strip = 'x86_64-w64-mingw32-strip'
[host_machine]
system = 'windows'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
EOF
options="--cross-file cross.ini --default-library static --buildtype release -Denable_tools=false -Denable_tests=false -Dprefix=$PWD/inst -Dlibdir=lib"
meson setup asm "$1" $options
meson setup plain "$1" $options -Denable_asm=false
ninja -C asm install
