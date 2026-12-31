#!/bin/bash
# Tests smbfs.c and our libsmb2 on Linux, against a Samba server that this
# starts for itself and throws away. Needs gcc, samba and smbclient, and root.
#   ./run_smbfs_test.sh [port] [smb.conf line] [expected version] [encrypted|signed]
#   ./run_smbfs_test.sh all      every kind of server, side by side
set -e
if [ "$1" = all ]; then
    n=4460; t=$(mktemp -d)
    while IFS='|' read -r line version how; do
        n=$((n + 1))
        SAN= "$0" $n "$line" $version $how > $t/$n 2>&1 < /dev/null &
        echo "$n: $line"
    done <<L
|311|encrypted
server max protocol = SMB2_02|202|signed
server max protocol = SMB2_10|210|signed
server max protocol = SMB3_00|300|encrypted
server max protocol = SMB3_02|302|encrypted
server smb encrypt = off|311|signed
server smb3 encryption algorithms = AES-256-GCM|311|signed
server smb3 signing algorithms = AES-128-CMAC|311|encrypted
L
    wait
    grep -H "FAIL\|good,\|noticed\|error\|ERROR" $t/* | sed "s|$t/||"
    ! grep -q "FAIL\|error\|ERROR" $t/*
    exit
fi
port=${1:-4455}; more=${2:-}
here=$(cd "$(dirname "$0")" && pwd)
S=$here/../../../../sdk/lib/3rdparty/libsmb2
W=$(mktemp -d /tmp/smbfs.XXXXXX); chmod 755 $W
mkdir -p $W/{obj,priv,run,lib,share/bulk,ro,guest}
chmod 777 $W/{share,share/bulk,guest}

for h in ARPA_INET FCNTL INTTYPES NETDB NETINET_IN NETINET_TCP POLL STDINT \
         STDIO STDLIB STRINGS STRING SYS_IOCTL SYS_SOCKET SYS_STAT SYS_TIME \
         SYS_TYPES SYS_UIO TIME UNISTD; do echo "#define HAVE_${h}_H 1"; done > $W/config.h
printf '#define HAVE_SOCKADDR_STORAGE 1\n#define HAVE_LINGER 1\n#define STDC_HEADERS 1\n' >> $W/config.h
F="-g -O2 ${SAN--fsanitize=address,undefined -fno-sanitize=alignment} $DEFS -DHAVE_CONFIG_H -D_U_= -I$W -I$S/include -I$S/include/smb2 -I$S/lib"
sed -n 's/^ *lib\/\(.*\.c\)$/\1/p' $S/CMakeLists.txt |
    xargs -P"$(nproc)" -I{} gcc $F -w -c $S/lib/{} -o $W/obj/{}.o
gcc $F -Wall -Wextra $here/../smbfs.c $here/smbfs_test.c $W/obj/*.o -lpthread -o $W/smbfs_test

cat > $W/smb.conf <<C
[global]
  netbios name = PAWNAS
  server role = standalone
  smb ports = $port
  map to guest = Bad User
  server min protocol = SMB2_02
  server signing = mandatory
  private dir = $W/priv
  passdb backend = tdbsam:$W/priv/passdb.tdb
  lock directory = $W/run
  state directory = $W/lib
  cache directory = $W/lib
  pid directory = $W/run
  ncalrpc dir = $W/run/ncalrpc
  log file = $W/smbd.log
  load printers = no
  disable spoolss = yes
  $(printf '%b' "$more")
[Family]
  path = $W/share
  read only = no
  valid users = paw
[Secret]
  path = $W/share
  read only = no
  valid users = paw
  smb encrypt = required
[ReadOnly]
  path = $W/ro
  valid users = paw
[Public]
  path = $W/guest
  guest ok = yes
  read only = no
C
(flock 9; id paw >/dev/null 2>&1 || useradd -M -s /usr/sbin/nologin paw) 9>/tmp/smbfs.lock
printf 'Moon#Glass1\nMoon#Glass1\n' | smbpasswd -c $W/smb.conf -s -a paw >/dev/null
echo "Hello from the home server" > $W/share/hello.txt
echo "Hi" > "$W/share/Grüße 🐾.txt"
head -c 20000000 /dev/urandom > $W/share/big.bin
for i in $(seq 600); do : > "$W/share/bulk/A rather long file name, number $i.txt"; done
smbd -D -s $W/smb.conf; sleep 1
r=0; timeout 170 $W/smbfs_test $port $W/run/smbd.pid ${3:-311} ${4:-encrypted} || r=$?
for how in old plain; do
    # What there is to cross out depends on the version
    case $how/${3:-311} in old/202|old/210|plain/311|plain/2*) continue;; esac
    python3 $here/meddler.py $((port + 1000)) $port $how & m=$!
    sleep .5; timeout 20 $W/smbfs_test $((port + 1000)) meddler || r=$?
    kill $m; wait $m 2>/dev/null || :
done
kill "$(cat $W/run/smbd.pid)"
[ -n "$KEEP" ] && echo "kept: $W" || rm -rf "$W"
exit $r
