#!/bin/bash
# outside.sh ADDRESS : tries a shared folder of a PawOS PC from another PC with Samba's smbclient.
# Needs the shares Family (read and write) and Look (the same folder, read only), user paw, password Moon#Glass1.
h=$1; W=$(mktemp -d); cd $W; good=0; bad=0
c() { timeout ${T:-120} smbclient -t 100 -U 'paw%Moon#Glass1' //$h/$1 -c "$2" 2>&1; }
ok() { if eval "$2" >/dev/null 2>&1; then good=$((good+1)); else bad=$((bad+1)); echo "BAD: $1"; fi; }
no() { ok "$1" "! { $2; }"; }
c Family 'deltree t; del big*; mkdir t' >/dev/null
head -c 20000000 /dev/urandom > big; : > empty; head -c 65537 /dev/urandom > odd
s=$(date +%s%N); c Family 'put big t\big; put empty t\empty; put odd t\odd' > log; e=$(( ($(date +%s%N)-s)/1000000 )); echo "20 MB there in $e ms"
s=$(date +%s%N); c Family 'get t\big big2; get t\empty empty2; get t\odd odd2' >> log; e=$(( ($(date +%s%N)-s)/1000000 )); echo "and back in $e ms"
ok "20 MB come back the same" 'cmp big big2'; ok "an empty file" 'cmp empty empty2'; ok "65537 bytes" 'cmp odd odd2'
ok "put over it" 'c Family "put odd t\big; get t\big big3"; cmp odd big3'
mkdir many; for i in $(seq 300); do echo $i > "many/file number $i.txt"; done
s=$(date +%s%N); (cd many; c Family 'cd t; mkdir many; cd many; prompt off; mput *' > ../log2); echo "300 small files in $(( ($(date +%s%N)-s)/1000000 )) ms"
ok "300 files are there" '[ $(c Family "ls t\many\*" | grep -c "file number") = 300 ]'
ok "only some" '[ $(c Family "ls \"t\many\file number 1?.txt\"" | grep -c "file number") = 10 ]'
ok "rename" 'c Family "rename t\odd t\ödd-ñ-日本.bin" ; c Family "ls t\*" | grep -q ödd-ñ-日本.bin'
ok "rename into another folder" 'c Family "rename t\empty t\many\moved"; c Family "ls t\many\moved" | grep -q moved'
no "rename over something" 'c Family "rename t\many\moved t\big" | grep -qv . '
ok "big still there" 'c Family "ls t\big" | grep -q 65537'
no "a folder with files goes away" 'c Family "rmdir t\many"; ! c Family "ls t\many\*" | grep -q number'
ok "delete" 'c Family "del t\many\moved"; ! c Family "ls t\many\moved" | grep -q "N  *0"'
ok "read only" 'c Look "put odd x" | grep -q ACCESS_DENIED && c Look "del hi.txt" | grep -q ACCESS_DENIED && c Look "mkdir x" | grep -q ACCESS_DENIED && c Look "get hi.txt h" && [ -s h ]'
ok "no way up" 'c Family "ls ..\ReactOS\*" | grep -qv explorer; c Family "get ..\ReactOS\win.ini w"; [ ! -e w ]'
ok "no device names" 'c Family "put odd t\con" | grep -q NT_STATUS; c Family "put odd t\com1.txt" | grep -q NT_STATUS'
# On the PC first: mklink /J C:\Fam\way-out C:\ReactOS (FAT32 has no junctions and says BAD here)
ok "no junction" 'c Family "ls way-out\*" | grep -q NT_STATUS; c Family "get way-out\win.ini w"; [ ! -e w ]; ! c Family ls | grep -q way-out'
ok "space" 'c Family du | grep -q "blocks of size"'
ok "wrong password" 'timeout 60 smbclient -U "paw%wrong" //$h/Family -c ls | grep -q LOGON_FAILURE'
ok "nobody" 'timeout 60 smbclient -N //$h/Family -c ls | grep -q "LOGON_FAILURE\|ACCESS_DENIED"'
ok "other share" 'timeout 60 smbclient -U "paw%Moon#Glass1" //$h/C\$ -c ls | grep -q BAD_NETWORK_NAME'
ok "SMB 1 and 2 are out" '! timeout 9 smbclient --option="client min protocol=NT1" -m NT1 -U "paw%Moon#Glass1" //$h/Family -c ls && ! timeout 9 smbclient -m SMB2_10 -U "paw%Moon#Glass1" //$h/Family -c ls'
head -c 3000000 big > six
s=$(date +%s); for i in 1 2 3 4 5 6; do (c Family "put six t\par$i; get t\par$i p$i" >/dev/null; cmp six p$i && echo same > r$i) & done; wait
ok "six at once" '[ $(cat r? | wc -l) = 6 ]'; echo "six PCs, 3 MB both ways: $(( $(date +%s)-s )) s"
ok "clean up" 'c Family "deltree t"; ! c Family ls | grep -q " t "'
echo "$good good, $bad bad"; cd /; rm -rf $W
