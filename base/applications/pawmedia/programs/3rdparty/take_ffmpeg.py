#!/usr/bin/env python3
"""Copies the few parts of FFmpeg the player uses into ./ffmpeg.

    python3 take_ffmpeg.py FFMPEG_SOURCE ASM_BUILD PLAIN_BUILD

ASM_BUILD is a folder where configure-ffmpeg.sh and make ran, PLAIN_BUILD one where only
"configure-ffmpeg.sh --disable-x86asm" ran. See README.md.
"""
import os, re, shutil, sys

src, asm, plain = map(os.path.abspath, sys.argv[1:4])
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ffmpeg')
shutil.rmtree(out, ignore_errors=True)
used, code, nasm = set(), [], []
extra = {'config.asm', 'config_components.asm'}

for d, _, files in os.walk(asm):
    for f in files:
        if not f.endswith('.o') or not os.path.exists(os.path.join(d, f[:-2] + '.d')):
            continue
        words = open(os.path.join(d, f[:-2] + '.d')).read().replace('\\\n', ' ').split()
        first = True
        for w in words[1:]:
            w = os.path.normpath(re.sub(r'^(\./)?src/+', '', w))
            if w.startswith('/') or w.endswith(':'):
                continue
            used.add(w)
            if first:
                first = False
                (nasm if w.endswith('.asm') else code).append(w)
used |= extra

# nasm's own lists leave the included files out
todo = list(nasm)
while todo:
    w = todo.pop()
    place = src if os.path.exists(os.path.join(src, w)) else asm
    for inc in re.findall(r'^\s*%include\s+"([^"]+)"', open(os.path.join(place, w)).read(), re.M):
        for guess in (inc, os.path.join(os.path.dirname(w), inc)):
            guess = os.path.normpath(guess)
            if guess not in used and any(os.path.exists(os.path.join(x, guess)) for x in (src, asm)):
                used.add(guess)
                todo.append(guess)
for w in sorted(used):
    place = src if os.path.exists(os.path.join(src, w)) else asm
    to = os.path.join(out, w)
    os.makedirs(os.path.dirname(to), exist_ok=True)
    shutil.copyfile(os.path.join(place, w), to)
for f in ('COPYING.LGPLv2.1', 'LICENSE.md', 'CREDITS', 'RELEASE'):
    shutil.copyfile(os.path.join(src, f), os.path.join(out, f))

# one config.h for both kinds of build: with nasm and without
a, p = (open(os.path.join(x, 'config.h')).read().splitlines() for x in (asm, plain))
assert len(a) == len(p)
lines = []
for x, y in zip(a, p):
    if 'FFMPEG_CONFIGURATION' in x:
        x = '#define FFMPEG_CONFIGURATION "see configure-ffmpeg.sh"'
    elif x != y:
        name = x.split()[1]
        assert re.fullmatch(r'#define \w+ 1', x) and y == '#define %s 0' % name, (x, y)
        x = '#define %s PAWOS_HAS_NASM' % name
    lines.append(x)
open(os.path.join(out, 'config.h'), 'w').write('\n'.join(lines) + '\n')
c = os.path.join(out, 'config.asm')
s = open(c).read()
open(c, 'w').write(s)
with open(os.path.join(out, 'files.cmake'), 'w') as f:
    for name, files in (('FFMPEG_SOURCE', code), ('FFMPEG_NASM', nasm)):
        f.write('set(%s\n    %s)\n' % (name, '\n    '.join(sorted(files))))
print(len(code), 'C files,', len(nasm), 'nasm files,', len(used), 'files in all')
