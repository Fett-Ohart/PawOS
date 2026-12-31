#!/bin/bash
# build-xaudio2.sh WINE OUT : the kit's 64-bit xaudio2_8.dll and xaudio2_9.dll from Wine 9.0's source (LGPL-2.1-or-later;
# FAudio inside it: zlib licence), with our patch for PCs without a sound device
# WINE = unpacked wine-9.0 with patches/wine-xaudio2-no-sound-device.patch applied (patch -p1)
set -e
w=$(realpath $1); mkdir -p $2; o=$(realpath $2); t=x86_64-w64-mingw32; b=$(mktemp -d); mkdir -p $b/wine
cp $w/include/wine/asm.h $w/include/wine/list.h $b/wine/; cp $w/include/x3daudio.h $w/include/xapofx.h $b/
cat > $b/wine/debug.h <<'H'
/* Wine's debug output, switched off */
#include <windef.h>
#define WINE_DEFAULT_DEBUG_CHANNEL(c) struct wine_unused_##c
#define TRACE(...) do { } while (0)
#define WARN(...) do { } while (0)
#define FIXME(...) do { } while (0)
#define ERR(...) do { } while (0)
#define TRACE_ON(c) 0
#define WARN_ON(c) 0
static inline const char *debugstr_guid(const void *g) { return ""; }
static inline const char *debugstr_w(const WCHAR *s) { return ""; }
static inline const char *debugstr_a(const char *s) { return ""; }
static inline const char *wine_dbgstr_guid(const void *g) { return ""; }
H
# Wine's names for its own debugger; mingw's structure has no room for them
mkdir $b/src; for c in x3daudio xapo xapofx xaudio_allocator xaudio_dll; do sed '/DebugInfo->Spare/d' $w/dlls/xaudio2_7/$c.c > $b/src/$c.c; done
for v in 8 9; do
  d=$b/$v; mkdir -p $d
  for i in xaudio2 xaudio2fx xapo; do $t-widl -h -DXAUDIO2_VER=$v -I$w/include -o $d/$i.h $w/include/$i.idl; done
  $t-widl -h -DXAUDIO2_VER=$v -I$w/include -o $d/xaudio_classes.h $w/dlls/xaudio2_7/xaudio_classes.idl
  { echo "LIBRARY xaudio2_$v.dll"; echo EXPORTS; awk '$2=="stdcall"||$2=="cdecl"{split($4,n,"(");print " " n[1] " @" $1}' $w/dlls/xaudio2_$v/xaudio2_$v.spec; } > $d/x.def
  f="-O2 -DXAUDIO2_VER=$v -D__WINESRC__ -DHAVE_WMADEC -DNDEBUG -DFAUDIO_WIN32_PLATFORM -D_WIN32_WINNT=0x0A00 -DCOBJMACROS -I$d -I$b -I$w/dlls/xaudio2_7 -I$w/libs/faudio/include -I$w/libs/faudio/src -Wno-attributes -w"
  for c in $w/libs/faudio/src/*.c; do $t-gcc $f -c $c -o $d/f_$(basename $c .c).o & done; wait
  for c in x3daudio xapo xapofx xaudio_allocator xaudio_dll; do $t-gcc $f -c $b/src/$c.c -o $d/$c.o & done; wait
  $t-gcc -shared -s -static -o $o/xaudio2_$v.dll $d/*.o $d/x.def -ladvapi32 -lole32 -luser32 -luuid -lmfplat -lmfreadwrite -lmfuuid -lpropsys -Wl,--kill-at
done
rm -rf "$b"; ls -la $o/xaudio2_*.dll
