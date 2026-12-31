"""dbgiso.py IN OUT [ENTRY] : same disc, but it starts the live desktop with the debug log on"""
import sys,shutil,mmap
shutil.copy(sys.argv[1],sys.argv[2]); e=(sys.argv[3] if len(sys.argv)>3 else 'LiveImg_Debug').encode()
with open(sys.argv[2],'r+b') as f:
    m=mmap.mmap(f.fileno(),0);i=m.find(b'[FREELOADER]');j=m.find(b'TimeOut=2',i);o=m[i:j]
    n=b'[FREELOADER]\r\nDefaultOS='+e+b'\r\n';assert i>0 and len(n)<=len(o)
    m[i:j]=n+b';'+b' '*(len(o)-len(n)-3)+b'\r\n';print('ok',len(o))
