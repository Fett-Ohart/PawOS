#!/bin/bash
# inject.sh RAWDISK : put our freshly built modules into an installed PawOS (FAT32, first partition), 64-bit and 32-bit halves
r=$1; o=$(python3 -c "import sys,struct;f=open(sys.argv[1],\"rb\").read(512);print(struct.unpack_from(\"<I\",f,446+8)[0]*512)" $r); export MTOOLS_SKIP_CHECK=1; i=$r@@$o
mcopy -o -i $i o2/drivers/network/afd/afd.sys ::/ReactOS/System32/drivers/afd.sys
mcopy -o -i $i o2/drivers/network/tcpip/tcpip.sys ::/ReactOS/System32/drivers/tcpip.sys
mcopy -o -i $i o2/ntoskrnl/ntkrnlmp/ntkrnlmp.exe ::/ReactOS/System32/ntkrnlmp.exe
mcopy -o -i $i o2/subsystems/csr/csrsrv/csrsrv.dll ::/ReactOS/System32/csrsrv.dll
mcopy -o -i $i o2/dll/wow64/wow64.dll ::/ReactOS/System32/wow64.dll
for h in "o2 System32" "o2/wow64-guest SysWOW64"; do set -- $h; mcopy -o -i $i $1/dll/win32/ktmw32/ktmw32.dll ::/ReactOS/$2/; done # new, so not found by the loop below
for p in ntdll/ntdll win32/kernel32/kernel32 win32/kernel32/kernel32_vista/kernel32_vista win32/advapi32/advapi32 win32/userenv/userenv win32/psapi/psapi win32/msafd/msafd win32/ws2_32/ws2_32 win32/mswsock/mswsock win32/crypt32/crypt32 win32/bcrypt/bcrypt win32/netapi32/netapi32 win32/shell32/shell32 win32/kernelbase/kernelbase win32/iphlpapi/iphlpapi win32/shcore/shcore win32/wshtcpip/wshtcpip win32/winmm/winmm win32/rpcrt4/rpcrt4 win32/bcryptprimitives/bcryptprimitives; do n=$(basename $p).dll
 for h in "o2 System32" "o2/wow64-guest SysWOW64"; do set -- $h
  mdir -b -i $i ::/ReactOS/$2/$n >/dev/null 2>&1 && mcopy -o -i $i $1/dll/$p.dll ::/ReactOS/$2/$n && echo "$2/$n"; done; done
for x in user32/user32 user32_vista/user32_vista $U; do n=$(basename $x).dll; mdir -b -i $i ::/ReactOS/System32/$n >/dev/null 2>&1 && mcopy -o -i $i o2/win32ss/user/$x.dll ::/ReactOS/System32/$n && echo "System32/$n"; done
for t in /tmp/sayfile.exe /tmp/stacks.exe /tmp/f64.exe /tmp/p64.exe /tmp/w64.exe /tmp/w32.exe; do [ -f $t ] && mcopy -o -i $i $t ::/$(basename $t); done
mcopy -o -i $i o2/win32ss/win32u/win32u.dll ::/ReactOS/System32/win32u.dll
mcopy -o -i $i cmds/st.cmd cmds/l.cmd ::/
