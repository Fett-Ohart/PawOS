#!/usr/bin/env python3
"""rom.py OUT.rom: the smallest video BIOS that Nouveau accepts. All ours, no NVIDIA code or data in it: a header, an empty
table list and a checksum. Everything Nouveau looks up in it comes back as "not there"."""
import struct, sys
SIZE = 64 * 512
r = bytearray(SIZE)
r[0:4] = b'\x55\xaa' + bytes([SIZE // 512, 0xcb])   # signature, size, "return" as the start-up code
struct.pack_into('<H', r, 0x18, 0x40)               # where the PCI header is
r[0x40:0x40 + 24] = struct.pack('<4sHHHHB3sHHBBH', b'PCIR', 0x10de, 0x1f91, 0, 24, 0, b'\0\x02\x03', SIZE // 512, 1, 0, 0x80, 0)
# the table list: name, version, header 12 bytes, entries of 6 bytes, how many
r[0x100:0x100 + 12] = b'\xff\xb8BIT\0' + struct.pack('<HBBBB', 0x0100, 12, 6, 3, 0)
r[0x10c:0x10c + 6] = struct.pack('<BBHH', ord('i'), 2, 16, 0x200)
r[0x112:0x118] = struct.pack('<BBHH', ord('P'), 2, 64, 0x220)
r[0x118:0x11e] = struct.pack('<BBHH', ord('I'), 1, 28, 0x260)     # 'I': start-up scripts, all zero: none
r[0x200:0x208] = bytes([4, 3, 2, 0x90, 1, 0, 0, 0])            # 'i': the version number
struct.pack_into('<I', r, 0x220 + 4, 0x280)         # 'P': speeds and voltages. Only the memory's table is there, with nothing in it
r[0x280:0x282] = bytes([0x11, 0x20])
r[-1] = -sum(r) & 0xff
open(sys.argv[1], 'wb').write(r)
