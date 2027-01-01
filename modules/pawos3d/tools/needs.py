"""needs.py DIR SYSTEM32 : which functions do the 64-bit programs in DIR ask for by name that this PawOS does not have?"""
import sys,os,re,subprocess,collections
from concurrent.futures import ThreadPoolExecutor
D,SYS=sys.argv[1:3]
api={m[1].lower():m[2].lower() for m in re.finditer(r'\(L"([^"]+)"\), RTL_CONSTANT_STRING\(L"([^"]+)"',open('/home/user/pawos/sdk/lib/apisets/apisets.table.c').read())}
def dump(f):
    t=subprocess.run(['x86_64-w64-mingw32-objdump','-p',f],capture_output=True,text=True,errors='replace').stdout;r={};c=None;delay=0
    for l in t.split('\n'):
        if 'delay import table' in l.lower():delay=1
        m=re.match(r'\s+DLL Name: (.*)',l)
        if m:c=r.setdefault((m[1].strip().lower(),delay),[]);continue
        if 'Export Tables' in l or 'PE File Base' in l:c=None
        m=re.match(r'\s+[0-9a-f]+\s+(?:<none>\s+[0-9a-f]+|\d+)\s+(\S+)$',l)
        if c is not None and m and m[1]!='<none>':c.append(m[1])
    i=t.find('[Ordinal/Name Pointer] Table');e=set(re.findall(r'\]\s+(?:\+base\[\s*\d+\]\s+)?(?:[0-9a-f]+\s+)?(\S+)$',t[i:],re.M)) if i>=0 else set()
    return ('pei-x86-64' in t),r,e
own=[os.path.join(p,f) for p,_,fs in os.walk(D) for f in fs if f.lower().endswith(('.exe','.dll'))]
sysd={f.lower():os.path.join(SYS,f) for f in os.listdir(SYS)}
with ThreadPoolExecutor(4) as x:o=dict(zip(own,x.map(dump,own)))
names={os.path.basename(f).lower() for f in own if o[f][0]};E={};miss=collections.defaultdict(lambda:collections.defaultdict(set));nodll=collections.defaultdict(set)
for f,(ok,imp,_) in o.items():
    if not ok:continue
    for (d,delay),n in imp.items():
        if d in names:continue
        h=api.get(re.sub(r'\.dll$','',d),d)
        who=os.path.basename(f)+(' (later)' if delay else '')
        if h not in sysd:nodll[d].add(who);continue
        if h not in E:E[h]=dump(sysd[h])[2]
        for x in n:
            if x not in E[h]:miss[h][x].add(who)
print('64-bit files:',len(names));print('\nMISSING DLLS')
for d,w in sorted(nodll.items()):print(' ',d,'<-',', '.join(sorted(w))[:150])
print('\nMISSING FUNCTIONS',sum(map(len,miss.values())))
for d,n in sorted(miss.items()):
    print(' ',d)
    for x,w in sorted(n.items()):print('     ',x,'<-',', '.join(sorted(w))[:120])
