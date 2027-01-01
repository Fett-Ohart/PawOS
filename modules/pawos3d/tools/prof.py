"""prof.py NAME N : where is the VM's processor? N samples of RIP, grouped by 64 KB"""
import sys,re,collections,vm
c=collections.Counter()
for i in range(int(sys.argv[2])):
    r=vm.mon(['info registers'],.03);m=re.search(r'RIP=(\w+)',r);h='HLT=1' in r;c['halt' if h else m[1][:-4]]+=1
for k,v in c.most_common(18):print(v,k)
