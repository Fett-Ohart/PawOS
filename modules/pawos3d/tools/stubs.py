"""stubs.py DIR... : which functions that the 64-bit files in DIR ask for are only empty shells in PawOS's .spec files?"""
import re,sys,os,subprocess,collections
sys.argv=[sys.argv[0]]+sys.argv[1:]; R='/home/user/pawos/'
spec={os.path.basename(l)[:-5].lower()+'.dll':R+l for l in subprocess.run(['git','-C',R,'ls-files','*.spec'],capture_output=True,text=True).stdout.split('\n') if l and 'vista' not in l and '_ros' not in l}
sh=collections.defaultdict(set)
for d,p in spec.items():
    for l in open(p,errors='replace'):
        if l.lstrip().startswith('#') or not re.search(r'@\s+stub\b|\s-stub\b',l) and not re.match(r'\s*\d+\s+stub\b',l):continue
        a=re.search(r'-arch=(\S+)',l)
        if a and 'x86_64' not in a[1] and '!i386' not in a[1] and 'win64' not in a[1]:continue
        v=re.search(r'-version=0x(\w+)-0x(\w+)',l)
        if v and int(v[2],16)<0xA00:continue
        m=re.search(r'(?:stub|stdcall|cdecl|varargs|extern)\s+((?:-\S+\s+)*)([\w?@$]+)',l)
        if m:sh[d].add(m[2])
api={m[1].lower():m[2].lower() for m in re.finditer(r'\(L"([^"]+)"\), RTL_CONSTANT_STRING\(L"([^"]+)"',open(R+'sdk/lib/apisets/apisets.table.c').read())}
out=collections.defaultdict(set)
for D in sys.argv[1:]:
    for p,_,fs in os.walk(D):
        for f in fs:
            if not f.lower().endswith(('.exe','.dll')):continue
            t=subprocess.run(['x86_64-w64-mingw32-objdump','-p',os.path.join(p,f)],capture_output=True,text=True,errors='replace').stdout
            if 'pei-x86-64' not in t:continue
            c=None
            for l in t.split('\n'):
                m=re.match(r'\s+DLL Name: (.*)',l)
                if m:d=m[1].strip().lower();c=api.get(re.sub(r'\.dll$','',d),d);continue
                if 'Export Tables' in l:c=None
                m=re.match(r'\s+[0-9a-f]+\s+(?:<none>\s+[0-9a-f]+|\d+)\s+(\S+)$',l)
                if c and m and m[1] in sh.get(c,()):out[(c,m[1])].add(f)
for (c,n),w in sorted(out.items()):print(f'{c:14}{n:42}',', '.join(sorted(w))[:110])
print(len(out))
