#!/usr/bin/env python3
"""steps.py amd-log.txt lxamdgpu.sys NAMES [LINES]: reads the log of a start with graft.steps=1 (kernel/mm.c, graft_step).
Shows the last LINES (default 40) with the register's name and the function that asked. The very last one is the suspect.
lxamdgpu.sys has to be the same file that was started. NAMES: "hexnumber name" per line, numbers in words of four bytes."""
import bisect, re, subprocess, sys

log, sysfile, names = sys.argv[1:4]
last = int(sys.argv[4]) if len(sys.argv) > 4 else 40
nm = [l.split() for l in subprocess.run(['nm', '-n', sysfile], capture_output=True, text=True).stdout.splitlines()]
code = [(int(p[0], 16), p[2]) for p in nm if len(p) == 3 and p[1] in 'tT']
start = {n: a for a, n in code}['graft_step']
places = [a for a, _ in code]
reg = {int(a, 16): n for a, n in (l.split() for l in open(names) if len(l.split()) == 2)}


def who(far):
    a = start - int(far, 16)
    a, n = a & (1 << 64) - 1, bisect.bisect(places, a & (1 << 64) - 1) - 1
    return f'{code[n][1]}+{a - code[n][0]:x}' if n >= 0 else '?'


def show(l):
    m = re.match(r'([RWB]) ([0-9a-f]+)(?: ([0-9a-f]+))?   ([0-9a-f]+)$', l)
    if not m: return l
    at = int(m[2], 16)
    where = f'bell {at // 4}' if m[1] == 'B' else reg.get(at // 4, hex(at // 4))
    return f"{ {'R': 'reads', 'W': 'writes', 'B': 'rings'}[m[1]]:7}{where}{' = ' + m[3] if m[3] else ''}   ({who(m[4])})"


for l in open(log, errors='replace').read().replace('\r', '').split('\n')[-last - 1:]: print(show(l))
