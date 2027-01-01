# lnk.py IN.lnk OUT.lnk TARGET ARGS COMMENT WORKDIR: a Start menu entry. Only strings and %variables%, no item list: it fits wherever PawOS is installed
import struct,sys
_,src,out,target,args,comment,work=sys.argv
b=lambda s:struct.pack('<H',len(s))+s.encode('utf-16le')
flags=0x4|0x10|0x20|0x80|0x200  # comment, folder, arguments, UTF-16, environment block
h=struct.pack('<I',0x4c)+bytes.fromhex('0114020000000000c000000000000046')+struct.pack('<II',flags,0)+b'\0'*24+struct.pack('<IIIHHII',0,0,1,0,0,0,0)
assert len(h)==76
env=struct.pack('<II',0x314,0xa0000001)+target.encode().ljust(260,b'\0')+target.encode('utf-16le').ljust(520,b'\0')
open(out,'wb').write(h+b(comment)+b(work)+b(args)+env+b'\0\0\0\0')
