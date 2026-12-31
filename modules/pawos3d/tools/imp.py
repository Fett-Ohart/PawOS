import sys,os,subprocess,re,shutil
S='/home/user/w3d/set'; SYS=sys.argv[1]; pool={os.path.basename(l.strip()).lower():l.strip() for l in open('/home/user/w3d/dl/all.txt')}
def dump(f): return subprocess.run(['x86_64-w64-mingw32-objdump','-p',f],capture_output=True,text=True,errors='replace').stdout
def imps(t):
    r={};c=None
    for l in t.split('\n'):
        m=re.match(r'\s+DLL Name: (.*)',l)
        if m:c=r.setdefault(m[1].lower(),[]);continue
        if l.startswith('The Export Tables') or l.startswith('PE File Base'):break
        m=re.match(r'\s+[0-9a-f]+\s+(?:<none>|[0-9a-f]+\s)?\s*(?:[0-9a-f]{4}\s+)?(\S+)$',l)
        if c is not None and m and not re.match(r'^[0-9a-f]{8,}$',m[1]):c.append(m[1])
    return r
def exps(t):
    i=t.find('[Ordinal/Name Pointer] Table'); return set(re.findall(r'\]\s+(?:\+base\[\s*\d+\]\s+)?(?:[0-9a-f]+\s+)?(\S+)$',t[i:],re.M)) if i>=0 else set()
sysd={f.lower():os.path.join(SYS,f) for f in os.listdir(SYS)}
q=[f.lower() for f in os.listdir(S)];seen=set();E={}
while q:
    f=q.pop()
    if f in seen: continue
    seen.add(f); p=next(os.path.join(S,x) for x in os.listdir(S) if x.lower()==f)
    for d,n in imps(dump(p)).items():
        loc={x.lower():x for x in os.listdir(S)}
        if d in loc: q.append(d);src=os.path.join(S,loc[d])
        elif d in sysd: src=sysd[d]
        elif d in pool: shutil.copy('/home/user/w3d/dl/'+pool[d],S); print('+',d,'for',f); q.append(d); continue
        else: print('NO DLL',d,'for',f,n); continue
        if d not in E:E[d]=exps(dump(src))
        miss=[x for x in n if x not in E[d]]
        if miss: print('MISSING',f,'->',d,miss)
