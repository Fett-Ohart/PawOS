#!/usr/bin/env python3
"""own-names.py KIT/3d : gives the kit's support libraries names of their own (libzstd.dll -> pawzstd.dll).

Many games ship libstdc++-6.dll, libwinpthread-1.dll and so on in another version, and only one file of a name can be
loaded. The new names are as long as the old ones, so they are changed in place in every file that asks for them.
"""
import os, re, sys
d = sys.argv[1]
names = {n: 'pawz1.dll' if n == 'zlib1.dll' else 'paw' + n[3:]
         for n in os.listdir(d) if n.endswith('.dll') and (n.startswith('lib') or n == 'zlib1.dll')}
for n in sorted(os.listdir(d)):
    if not n.endswith(('.dll', '.exe')): continue
    p = os.path.join(d, n); b = open(p, 'rb').read(); a = b
    for old, new in names.items():
        assert len(old) == len(new)
        b = re.sub(rb'(?<![\w.+-])' + re.escape(old.encode()) + rb'\0', new.encode() + b'\0', b)
    if n in names: os.remove(p); p = os.path.join(d, names[n])
    if a != b or n in names: open(p, 'wb').write(b)
print(len(names), 'renamed')
