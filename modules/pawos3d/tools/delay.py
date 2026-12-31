"""delay.py DIR SYS : delay-loaded functions the 64-bit programs in DIR ask for that our DLLs in SYS lack (needs.py only sees the ordinary ones)"""
import pefile,sys,os,re,collections
D,S=sys.argv[1:3]
key=lambda n:n.rsplit('-',1)[0]
rows=re.findall(r'\(L"([^"]+)"\), RTL_CONSTANT_STRING\(L"([^"]+)"\), ([^}]*)\}',open('/home/user/pawos/sdk/lib/apisets/apisets.table.c').read())
exact={a.lower():t.lower() for a,t,v in rows};near={}
for a,t,v in rows:
    if 'WIN10' in v:near[key(a.lower())]=t.lower()
E={};out=collections.defaultdict(set)
def ex(p):
    if p not in E:
        q=pefile.PE(p,fast_load=True);q.parse_data_directories([0]);E[p]={e.name.decode() for e in q.DIRECTORY_ENTRY_EXPORT.symbols if e.name} if hasattr(q,'DIRECTORY_ENTRY_EXPORT') else set()
    return E[p]
own={f.lower() for r,_,fs in os.walk(D) for f in fs}
for r,_,fs in os.walk(D):
    for f in fs:
        if not f.lower().endswith(('.dll','.exe')):continue
        try:q=pefile.PE(os.path.join(r,f),fast_load=True)
        except Exception:continue
        if q.FILE_HEADER.Machine!=0x8664:continue
        q.parse_data_directories([13])
        for e in getattr(q,'DIRECTORY_ENTRY_DELAY_IMPORT',[]):
            n=e.dll.decode().lower()
            if n in own:continue
            b=n[:-4] if n.endswith('.dll') else n
            t=exact.get(b) or near.get(key(b)) if b.startswith(('api-','ext-')) else n
            p=os.path.join(S,t or '?')
            if not os.path.exists(p):out[f'{n} -> {t}: NO DLL'].add(f);continue
            for i in e.imports:
                if i.name and i.name.decode() not in ex(p):out[f'{n} -> {t}: {i.name.decode()}'].add(f)
for k,v in sorted(out.items()):print(k,'<-',', '.join(sorted(v))[:120])
