# iso-swap.py IN.iso OUT.iso PATH=FILE ...: swaps the contents of files that are on a disc; new contents go at its end
import sys,struct,shutil
src,out=sys.argv[1:3]; shutil.copyfile(src,out); f=open(out,'r+b'); S=2048
f.seek(16*S); pvd=f.read(S); assert pvd[1:6]==b'CD001'
def find(lba,size,name):
    f.seek(lba*S); d=f.read(size); p=0
    while p<size:
        n=d[p]
        if not n: p=(p//S+1)*S; continue
        nm=d[p+33:p+33+d[p+32]].split(b';')[0].rstrip(b'.').lower()
        if nm==name.lower().encode(): return lba*S+p,struct.unpack_from('<I',d,p+2)[0],struct.unpack_from('<I',d,p+10)[0]
        p+=n
    raise SystemExit('not on the disc: '+name)
both=lambda v:struct.pack('<I',v)+struct.pack('>I',v)
for a in sys.argv[3:]:
    path,new=a.split('=',1); lba,size=struct.unpack_from('<I',pvd,158)[0],struct.unpack_from('<I',pvd,166)[0]
    for part in path.strip('/').split('/'): rec,lba,size=find(lba,size,part)
    data=open(new,'rb').read(); f.seek(0,2); end=(f.tell()+S-1)//S; f.seek(end*S); f.write(data+b'\0'*(-len(data)%S))
    f.seek(rec+2); f.write(both(end)+both(len(data)))
f.seek(0,2); f.write(b'\0'*S*16); n=f.tell()//S; f.seek(16*S+80); f.write(both(n))
