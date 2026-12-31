"""pcap.py FILE : one line per packet"""
import struct,sys
b=open(sys.argv[1],'rb').read();o=24;t0=None
while o+16<=len(b):
    s,u,n,_=struct.unpack('<4I',b[o:o+16]);p=b[o+16:o+16+n];o+=16+n;t=s+u/1e6;t0=t0 or t
    if p[12:14]!=b'\x08\0':print('%.3f eth %s'%(t-t0,p[12:14].hex()));continue
    ip=p[14:];h=(ip[0]&15)*4;a='.'.join(map(str,ip[12:16]));c='.'.join(map(str,ip[16:20]));L=struct.unpack('>H',ip[2:4])[0]
    if ip[9]==6:
        q=ip[h:L];sp,dp,sq,ak,of=struct.unpack('>HHIIH',q[:14]);d=(of>>12)*4;print('%.3f %s:%d > %s:%d %s seq %d ack %d win %d data %d'%(t-t0,a,sp,c,dp,''.join(f for f,m in zip('FSRPAU',(1,2,4,8,16,32)) if of&m),sq,ak,struct.unpack('>H',q[14:16])[0],len(q)-d),q[d:d+30].hex())
    else:print('%.3f %s > %s proto %d %s'%(t-t0,a,c,ip[9],ip[h+8:h+60]))
