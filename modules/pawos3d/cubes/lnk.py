# lnk.py OUT.lnk TARGET ARGS COMMENT WORKDIR ICONFILE: a Start menu entry. Only strings and %variables%, no item list: it fits wherever PawOS is installed.
# The path stands in the location part too: PawOS's shell reads it from there, not from the environment block.
import struct,sys
_,out,target,args,comment,work,icon=sys.argv
b=lambda s:struct.pack('<H',len(s))+s.encode('utf-16le')
flags=0x2|0x4|0x10|0x20|0x40|0x80|0x200  # location, comment, folder, arguments, icon, UTF-16, environment block
h=struct.pack('<I',0x4c)+bytes.fromhex('0114020000000000c000000000000046')+struct.pack('<II',flags,0)+b'\0'*24+struct.pack('<IIIHHII',0,0,1,0,0,0,0)
assert len(h)==76
vol=struct.pack('<IIII',17,3,0,16)+b'\0'
path=target.encode()+b'\0'
loc=struct.pack('<IIIIII',28,1,28,28+len(vol),0,28+len(vol)+len(path))+vol+path+b'\0'
loc=struct.pack('<I',len(loc)+4)+loc
env=struct.pack('<II',0x314,0xa0000001)+target.encode().ljust(260,b'\0')+target.encode('utf-16le').ljust(520,b'\0')
open(out,'wb').write(h+loc+b(comment)+b(work)+b(args)+b(icon)+env+b'\0\0\0\0')
