#!/bin/bash
# base.sh : VM disk "s" = installed PawOS (VM d) plus the files Steam ends up with after its own update, taken from a reference install in Wine, to save the 12 minute update on every try
cd /home/user/w3d; mkdir -p vm/s; qemu-img convert -O raw vm/d/hd.qcow2 vm/s/hd.raw; o=$(python3 -c "import struct;print(struct.unpack_from('<I',open('vm/s/hd.raw','rb').read(512),454)[0]*512)"); export MTOOLS_SKIP_CHECK=1
( cd "wine/s/drive_c/Program Files (x86)/Steam"; mcopy -s -m -n -o -Q -i /home/user/w3d/vm/s/hd.raw@@$o $(ls | grep -v "^logs$\|^config$\|^userdata$\|^steamapps$\|^appcache$\|^dumps$\|ssfn") "::/Program Files (x86)/Steam/" )
mcopy -n -o -i vm/s/hd.raw@@$o /tmp/pull/inst "::/Program Files (x86)/Steam/package/steam_client_win64.installed"
qemu-img convert -O qcow2 vm/s/hd.raw vm/s/hd.qcow2; rm /home/user/w3d/vm/s/hd.raw
