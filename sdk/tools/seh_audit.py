#!/usr/bin/env python3
"""Finds _SEH2_TRY blocks that protect nothing in a finished amd64 GCC build.

PROJECT:   PawOS build tools
LICENSE:   GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
COPYRIGHT: Copyright 2026 Rune Paw

pseh2_64.h marks a block with two labels. When the compiler puts the end before the beginning, the
block is empty and its exceptions are never caught. Usage: seh_audit.py <build folder> [nm program]
It can't see a block that lost only a part of its code.
"""
import bisect
import os
import re
import subprocess
import sys

nm = sys.argv[2] if len(sys.argv) > 2 else 'x86_64-w64-mingw32-nm'
bad = total = 0
for root, _, files in os.walk(sys.argv[1]):
    for name in sorted(files):
        if not name.lower().endswith(('.sys', '.exe', '.dll', '.drv', '.cpl', '.ocx')):
            continue
        out = subprocess.run([nm, os.path.join(root, name)], capture_output=True, text=True).stdout
        symbols = sorted((int(line[:16], 16), line.split()[-1]) for line in out.splitlines()
                         if re.match(r'[0-9a-f]{16} [tT] ', line))
        functions = [s for s in symbols if '__seh2' not in s[1] and s[1] != '.text']
        starts = [address for address, _ in functions]
        blocks = {}
        for address, symbol in symbols:
            label = re.match(r'__seh2\$\$(begin_try|end_try)__(\d+)', symbol)
            index = bisect.bisect_right(starts, address) - 1
            if label and index >= 0:
                blocks.setdefault((functions[index][1], label[2]), {})[label[1]] = address
        for (function, line), block in blocks.items():
            if len(block) == 2:
                total += 1
                if block['begin_try'] >= block['end_try']:
                    bad += 1
                    print(f'{name}: {function}, line {line}')
print(f'{bad} of {total} blocks protect nothing')
