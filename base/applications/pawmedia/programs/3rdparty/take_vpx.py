#!/usr/bin/env python3
"""Copies the parts of libvpx (the VP8 encoder) the recorder uses into ./vpx.

    python3 take_vpx.py LIBVPX_SOURCE BUILD

BUILD is the folder where build-vpx.sh ran. See README.md.
"""
import os, re, shutil, sys

src, build = map(os.path.abspath, sys.argv[1:3])
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'vpx')
shutil.rmtree(out, ignore_errors=True)
used, code, nasm = {'LICENSE', 'PATENTS', 'AUTHORS', 'vpx/vp8cx.h', 'vpx/vpx_encoder.h', 'vpx/vp8.h'}, [], []
own = ['vp8_rtcd.h', 'vpx_config.asm', 'vpx_config.c', 'vpx_config.h', 'vpx_dsp_rtcd.h', 'vpx_scale_rtcd.h', 'vpx_version.h']

for d, _, files in os.walk(build):
    for f in files:
        if not f.endswith('.o') or f.endswith('.cc.o') or f == 'vpx_config.c.o':
            continue
        name = os.path.relpath(os.path.join(d, f), build)[:-2]
        (nasm if name.endswith('.asm') else code).append(name)
        used.add(name)
        dep = os.path.join(build, name + '.d')
        if name.endswith('.c'):
            for w in open(dep).read().replace('\\\n', ' ').split():
                w = os.path.normpath(os.path.join(build, w))
                if w.startswith(src + os.sep):
                    used.add(os.path.relpath(w, src))
todo = list(nasm)
while todo:
    w = todo.pop()
    for inc in re.findall(r'^\s*%include\s+"([^"]+)"', open(os.path.join(src, w)).read(), re.M):
        if os.path.exists(os.path.join(src, inc)) and inc not in used:
            used.add(inc)
            todo.append(inc)
for w in sorted(used):
    to = os.path.join(out, w)
    os.makedirs(os.path.dirname(to), exist_ok=True)
    shutil.copyfile(os.path.join(src, w), to)
for w in own:
    shutil.copyfile(os.path.join(build, w), os.path.join(out, w))
# the real one holds folder names of whoever built it
c = os.path.join(out, 'vpx_config.c')
s = re.sub(r'cfg = ".*"', 'cfg = "see build-vpx.sh"', open(c).read())
open(c, 'w').write(s)
code.append('vpx_config.c')
with open(os.path.join(out, 'files.cmake'), 'w') as f:
    for name, files in (('VPX_SOURCE', code), ('VPX_NASM', nasm)):
        f.write('set(%s\n    %s)\n' % (name, '\n    '.join(sorted(files))))
print(len(code), 'C files,', len(nasm), 'nasm files,', len(used), 'files in all')
