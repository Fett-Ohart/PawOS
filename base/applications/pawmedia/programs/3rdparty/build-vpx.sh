#!/bin/bash
# libvpx, the VP8 encoder (recordings as WebM). Run it in an empty folder, then take_vpx.py:
#   bash build-vpx.sh LIBVPX_SOURCE
set -e
CROSS=x86_64-w64-mingw32- "$1/configure" --target=x86_64-win64-gcc --as=nasm --disable-vp9 --disable-vp8-decoder \
 --enable-vp8-encoder --enable-realtime-only --enable-multithread --enable-runtime-cpu-detect --disable-postproc \
 --disable-webm-io --disable-libyuv --disable-examples --disable-tools --disable-docs --disable-unit-tests
make -j4
