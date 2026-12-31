#!/usr/bin/env python3
"""rebase.py FOLDER [START] : gives every 32-bit DLL in FOLDER a place in memory of its own.

32-bit code names its own addresses, so a DLL that can't have the place it asks for is rewritten at every start.
For LLVM that is 140 MB. The places here (from 0x50000000) are usually free, and the DLLs no longer ask to be moved.
"""
import os, struct, sys
d = sys.argv[1]; at = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x50000000
for n in sorted(os.listdir(d), key=lambda n: -os.path.getsize(os.path.join(d, n))):
    if not n.endswith('.dll'): continue
    p = os.path.join(d, n); b = bytearray(open(p, 'rb').read())
    pe, = struct.unpack_from('<I', b, 0x3c); o = pe + 24
    if struct.unpack_from('<H', b, o)[0] != 0x10b: continue
    old, = struct.unpack_from('<I', b, o + 28); size, = struct.unpack_from('<I', b, o + 56)
    flags, = struct.unpack_from('<H', b, o + 70); rva, length = struct.unpack_from('<II', b, o + 96 + 5 * 8)
    count, = struct.unpack_from('<H', b, pe + 6); opt, = struct.unpack_from('<H', b, pe + 20)
    if not length: print('no relocations:', n); continue
    sec = [struct.unpack_from('<IIII', b, o + opt + 40 * i + 8) for i in range(count)]  # vsize, va, rawsize, raw
    def pos(v):
        for vs, va, rs, raw in sec:
            if va <= v < va + rs: return raw + v - va
        raise ValueError('address outside the file')
    move = at - old; q = pos(rva); end = q + length; n4 = 0
    while q < end:
        page, block = struct.unpack_from('<II', b, q)
        if not block: break
        for (e,) in struct.iter_unpack('<H', b[q + 8:q + block]):
            if e >> 12 == 3:
                f = pos(page + (e & 0xfff)); struct.pack_into('<I', b, f, (struct.unpack_from('<I', b, f)[0] + move) & 0xffffffff); n4 += 1
            elif e >> 12: raise ValueError('kind of relocation %d' % (e >> 12))
        q += block
    struct.pack_into('<I', b, o + 28, at); struct.pack_into('<H', b, o + 70, flags & ~0x40); struct.pack_into('<I', b, o + 64, 0)
    open(p, 'wb').write(b); print('%08x %-24s %d places' % (at, n, n4)); at = (at + size + 0x1ffff) & ~0xffff
