#!/bin/bash
# pull.sh NAME FILE.. : read files out of a running VM's disk (paths like /Program Files (x86)/Steam/logs/x), into /tmp/pull
cd /home/user/w3d; n=$1; shift; mkdir -p /tmp/pull; python3 vm.py $n mon stop >/dev/null; qemu-img convert -U -O raw vm/$n/hd.qcow2 /tmp/pull/hd.raw; python3 vm.py $n mon cont >/dev/null
o=$(python3 -c "import struct;f=open('/tmp/pull/hd.raw','rb').read(512);print(struct.unpack_from('<I',f,454)[0]*512)"); export MTOOLS_SKIP_CHECK=1
for f in "$@"; do mcopy -n -o -i /tmp/pull/hd.raw@@$o "::$f" /tmp/pull/; done; echo $o > /tmp/pull/off
