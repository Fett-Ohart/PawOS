#!/usr/bin/env python3
"""check-firmware.py CHIP FOLDER: is every file there that families/nvidia/firmware.tsv lists for this chip, and is it the right one?
FOLDER is what becomes system32\\drivers\\firmware. Run it on every kit and disc before somebody gets it."""
import hashlib, os, sys
chip, folder = sys.argv[1:]
lines = [l.rstrip('\n').split('\t') for l in open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '../kernel/families/nvidia/firmware.tsv'))]
good = bad = 0
for l in lines:
    if l[0] != chip: continue
    # one big file serves several chips: a copy under the chip's own name is as good
    names = [l[3], 'nvidia/%s/%s' % (chip, l[3].split('/', 2)[2])]
    if any(os.path.exists(f) and hashlib.sha256(open(f, 'rb').read()).hexdigest() == l[5] for f in (os.path.join(folder, n) for n in names)): good += 1
    else: bad += 1; print('missing or wrong:', l[3])
if not any(f.startswith('LICENCE.nvidia') for f in os.listdir(folder)): bad += 1; print('missing: LICENCE.nvidia')
print('%s: %d right, %d missing or wrong' % (chip, good, bad))
sys.exit(bad > 0 or not good)
