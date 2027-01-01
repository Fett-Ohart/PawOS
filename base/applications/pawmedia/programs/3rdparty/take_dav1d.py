#!/usr/bin/env python3
"""Copies the parts of dav1d (AV1 videos) the player uses into ./dav1d.

    python3 take_dav1d.py DAV1D_SOURCE BUILD

BUILD is the folder where build-dav1d.sh ran. See README.md.
"""
import json, os, re, shutil, subprocess, sys

src, build = map(os.path.abspath, sys.argv[1:3])
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'dav1d')
shutil.rmtree(out, ignore_errors=True)
used, code, tmpl = set(), set(), set()

deps = subprocess.run(['ninja', '-C', os.path.join(build, 'asm'), '-t', 'deps'], capture_output=True, text=True, check=True)
for line in deps.stdout.splitlines():
    if line.startswith(' '):
        f = os.path.normpath(os.path.join(build, 'asm', line.strip()))
        if f.startswith(src + os.sep):
            used.add(os.path.relpath(f, src))
for c in json.load(open(os.path.join(build, 'asm', 'compile_commands.json'))):
    f = os.path.relpath(os.path.normpath(os.path.join(c['directory'], c['file'])), src)
    if f.startswith('src/') and f.endswith('.c'):
        (tmpl if '-DBITDEPTH=' in c['command'] else code).add(f)
used = {f for f in used if f.startswith(('src/', 'include/'))}
commands = subprocess.run(['ninja', '-C', os.path.join(build, 'asm'), '-t', 'commands'], capture_output=True, text=True, check=True)
nasm = set(re.findall(r'src/x86/\w+\.asm', commands.stdout))
used |= code | tmpl | nasm
todo = list(nasm)
while todo:
    w = todo.pop()
    for inc in re.findall(r'^\s*%include\s+"([^"]+)"', open(os.path.join(src, w)).read(), re.M):
        for guess in (inc, 'src/' + inc):
            if os.path.exists(os.path.join(src, guess)) and guess not in used:
                used.add(guess)
                todo.append(guess)
used.add('COPYING')
for w in sorted(used):
    to = os.path.join(out, w)
    os.makedirs(os.path.dirname(to), exist_ok=True)
    shutil.copyfile(os.path.join(src, w), to)

# one config.h for both kinds of build: with nasm and without
a, p = (open(os.path.join(build, x, 'config.h')).read().splitlines() for x in ('asm', 'plain'))
different = [x for x, y in zip(a, p) if x != y]
assert len(a) == len(p) and different == ['#define HAVE_ASM 1'], different
open(os.path.join(out, 'config.h'), 'w').write('\n'.join(a).replace('#define HAVE_ASM 1', '#define HAVE_ASM PAWOS_HAS_NASM') + '\n')
shutil.copyfile(os.path.join(build, 'asm', 'config.asm'), os.path.join(out, 'config.asm'))
version = re.search(r"version: '([\d.]+)'", open(os.path.join(src, 'meson.build')).read()).group(1)
open(os.path.join(out, 'vcs_version.h'), 'w').write('#define DAV1D_VERSION "%s"\n' % version)
with open(os.path.join(out, 'files.cmake'), 'w') as f:
    for name, files in (('DAV1D_SOURCE', code), ('DAV1D_BITDEPTH_SOURCE', tmpl), ('DAV1D_NASM', nasm)):
        f.write('set(%s\n    %s)\n' % (name, '\n    '.join(sorted(files))))
print(version, len(code), len(tmpl), 'C files,', len(nasm), 'nasm files,', len(used), 'files in all')
