#!/bin/bash
# build.sh : build the 3D test programs with mingw-w64
cd "$(dirname "$0")"; CC="/usr/bin/x86_64-w64-mingw32-gcc -O2 -s -static -I."
$CC vkcube.c -o vkcube.exe ../dl/x/loader/mingw64/lib/libvulkan-1.dll.a -lgdi32 && $CC d3d11cube.c -o d3d11cube.exe -ld3d11 -ldxgi -lgdi32 && $CC d3d12cube.c -o d3d12cube.exe -ld3d12 -ldxgi -lgdi32 && $CC wait.c -o waitcheck.exe && $CC tls.c -o tlscheck.exe && $CC -shared tlsdll.c -o tlsdll.dll && cp *.exe ../set/ && mkdir -p ../cd/tls && for i in $(seq 0 39); do cp tlsdll.dll ../cd/tls/t$i.dll; done
# the network and certificate tests, once per half
for a in x86_64:64 i686:32; do for t in netcheck:ws2_32 certcheck:crypt32 filecheck:kernel32 timecheck:kernel32 listcheck:kernel32 tokencheck:advapi32 proclist:kernel32 waitreg:kernel32 patchchild:kernel32 srwcheck:kernel32 ldrlock:kernel32 rtcheck:kernel32 pausestress:user32 viewstress:kernel32 mmclock:winmm loopcheck:ws2_32 acceptex:ws2_32 bigsend:ws2_32; do
  /usr/bin/${a%:*}-w64-mingw32-gcc -O2 -s -static -D_WIN32_WINNT=0x0601 -I. ${t%:*}.c -o ${t%:*}${a#*:}.exe -l${t#*:}; done; done
/usr/bin/i686-w64-mingw32-gcc -O2 -s -static d3d9cube.c -o d3d9cube.exe -ld3d9 -lgdi32
for a in x86_64:64 i686:32; do /usr/bin/${a%:*}-w64-mingw32-gcc -O2 -s -static exitlock.c -o exitlock${a#*:}.exe; done
# 64-bit only: 32-bit Windows programs have no function tables
$CC fntable.c -o fntable64.exe
$CC -mavx avxcheck.c -o avxcheck64.exe
$CC -static -mavx -Wa,-muse-unaligned-vector-move avxfault.c -o avxfault64.exe
$CC -static -mavx2 -mfma -mf16c -mbmi2 -mlzcnt -mbmi -Wa,-muse-unaligned-vector-move avxops.c -o avxops64.exe
$CC cbwalk.c -o cbwalk64.exe -luser32
$CC netadapt.c -o netadapt64.exe -lws2_32 -liphlpapi -lole32 -loleaut32 -luuid
# C library math against known values, and many threads locking one file; once per half
for a in x86_64:64 i686:32; do for t in mathcheck lockstress; do /usr/bin/${a%:*}-w64-mingw32-gcc -O2 -s -static -I. $t.c -o $t${a#*:}.exe; done; done
# where libraries are looked for, one folder per half: SET/64 and SET/32
for a in x86_64:64 i686:32; do g="/usr/bin/${a%:*}-w64-mingw32-gcc -O2 -s -static"; d=dllsearch${a#*:}; mkdir -p $d/side
 echo '__declspec(dllexport) int help(void){return 1;}' > $d/h.c; echo '__declspec(dllimport) int help(void);__declspec(dllexport) int mine(void){return help();}' > $d/m.c
 $g -shared $d/h.c -o $d/side/dllhelp.dll -Wl,--out-implib,$d/h.a; $g -shared $d/m.c $d/h.a -o $d/side/dllmain.dll; $g -shared $d/h.c -o $d/dllapp.dll; $g -I. dllsearch.c -o $d/dllsearch.exe; rm $d/h.c $d/m.c $d/h.a; done
