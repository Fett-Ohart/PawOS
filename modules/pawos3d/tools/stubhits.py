"""stubhits.py DIR : functions the 64-bit programs in DIR import whose PawOS version is an empty shell that stops the program when called"""
import pefile,os,re,sys,glob,collections
st=collections.defaultdict(set)
for f in glob.glob('/home/user/w3d/o2/**/*_stubs.c',recursive=True):
    if 'wow64-guest' in f:continue
    m=os.path.basename(f)[:-8].lower()
    for x in re.findall(r'calling stub (\w+)|__wine_spec_unimplemented_stub\("[^"]+",\s*"?(\w+)',open(f,errors='replace').read()):st[m]|={i for i in x if i}
rows=re.findall(r'\(L"([^"]+)"\), RTL_CONSTANT_STRING\(L"([^"]+)"\), ([^}]*)\}',open('/home/user/pawos/sdk/lib/apisets/apisets.table.c').read())
key=lambda n:n.rsplit('-',1)[0];near={key(a.lower()):t.lower() for a,t,v in rows if 'WIN10' in v}
out=collections.defaultdict(set)
for r,_,fs in os.walk(sys.argv[1]):
    for f in fs:
        if not f.lower().endswith(('.dll','.exe')):continue
        try:q=pefile.PE(os.path.join(r,f),fast_load=True)
        except Exception:continue
        if q.FILE_HEADER.Machine!=0x8664:continue
        q.parse_data_directories([1,13])
        for a in('DIRECTORY_ENTRY_IMPORT','DIRECTORY_ENTRY_DELAY_IMPORT'):
            for e in getattr(q,a,[]):
                n=e.dll.decode().lower().removesuffix('.dll')
                if n.startswith(('api-','ext-')):n=near.get(key(n),n).removesuffix('.dll')
                for i in e.imports:
                    if i.name and i.name.decode() in st.get(n,()):out[n+' '+i.name.decode()].add(f)
print(sum(map(len,st.values())),'stubs known')
for k,v in sorted(out.items()):print(k,'<-',', '.join(sorted(v))[:110])
