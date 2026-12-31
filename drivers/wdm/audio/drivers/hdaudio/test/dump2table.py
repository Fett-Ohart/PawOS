#!/usr/bin/env python3
"""Turns a Linux sound chip description (/proc/asound/card*/codec#*) into the table that QEMU's hda-laptop reads."""
import re, sys
out=[]; nid=None; wc={}; caps={}
P=lambda n,i,v: out.append(f"P {n:#x} {i:#x} {v:#x}")
def amp(l):
    if 'N/A' in l: return None
    m=re.search(r'ofs=(\w+), nsteps=(\w+), stepsize=(\w+), mute=(\w+)',l)
    o,n,s,mu=(int(x,16) for x in m.groups())
    return o|n<<8|s<<16|mu<<31
nodes=[]; pend=None; rates=0; conn=False
for l in open(sys.argv[1],encoding='utf-8',errors='replace'):
    s=l.strip()
    if s.startswith('Codec:') and nodes: break  # a file with several chips: only the first
    if m:=re.match(r'Vendor Id: (\w+)',s): P(0,0,int(m[1],16)); P(0,4,1<<16|1)
    elif m:=re.match(r'Subsystem Id: (\w+)',s): out.append(f"S {int(m[1],16):#x}")
    elif m:=re.match(r'Revision Id: (\w+)',s): P(0,2,int(m[1],16))
    elif m:=re.match(r'Node (\w+) \[(.*?)\] wcaps (\w+)',s):
        if conn: pass
        nid=int(m[1],16); wc[nid]=int(m[3],16); nodes.append(nid); P(nid,9,wc[nid]); conn=False
    elif m:=re.match(r'(Default )?Amp-(In|Out) caps:',s):
        v=amp(s); pid=0xd if m[2]=='In' else 0x12
        if m[1]: P(1,pid,v or 0)
        elif v is not None and wc[nid]&8: P(nid,pid,v)
    elif m:=re.match(r'Amp-(In|Out) vals:',s):
        for i,p in enumerate(re.findall(r'\[(\w+)(?: (\w+))?\]',s)):
            out.append(f"A {nid:#x} {int(m[1]=='Out')} {i} {int(p[0],16):#x} {int(p[1] or p[0],16):#x}")
    elif m:=re.match(r'Pincap (\w+)',s): P(nid,0xc,int(m[1],16))
    elif m:=re.match(r'Pin Default (\w+)',s): out.append(f"D {nid:#x} {int(m[1],16):#x}")
    elif m:=re.match(r'rates \[(\w+)\]',s): rates=int(m[1],16)
    elif m:=re.match(r'bits \[(\w+)\]',s): P(nid or 1,0xa,rates|int(m[1],16)<<16)
    elif m:=re.match(r'formats \[(\w+)\]',s): P(nid or 1,0xb,int(m[1],16))
    elif m:=re.match(r'Connection: (\d+)',s): conn=True; P(nid,0xe,int(m[1])); continue
    elif conn and re.match(r'0x',s):
        c=s.split(); out.append(f"C {nid:#x} "+' '.join(x.rstrip('*') for x in c))
        for i,x in enumerate(c):
            if x.endswith('*'): out.append(f"X {nid:#x} {i}")
    elif m:=re.match(r'Processing caps: benign=(\d+), ncoeff=(\d+)',s): P(nid,0x10,int(m[1])|int(m[2])<<8)
    conn=False if conn and not re.match(r'Connection',s) else conn
P(1,4,min(nodes)<<16|(max(nodes)-min(nodes)+1)); P(1,5,0x101); P(1,8,0x10101); P(1,0xf,0x4000000f&0xf)
print('\n'.join(out))
