"""memfind.py VM HEXPATTERN [AFTER] : look for bytes in a running VM's memory"""
import sys,re
pid=int(open(f'/home/user/w3d/vm/{sys.argv[1]}/pid').read());pat=bytes.fromhex(sys.argv[2]);n=int(sys.argv[3]) if len(sys.argv)>3 else 96
best=max((tuple(int(x,16) for x in l.split()[0].split('-')) for l in open(f'/proc/{pid}/maps')),key=lambda r:r[1]-r[0])
m=open(f'/proc/{pid}/mem','rb',0);a,b=best;C=64<<20;p=a;hits=0
while p<b and hits<20:
    m.seek(p);d=m.read(min(C+4096,b-p));i=d.find(pat)
    while 0<=i<C and hits<20:
        print(hex(p+i-a),d[i:i+n]);hits+=1;i=d.find(pat,i+1)
    p+=C
