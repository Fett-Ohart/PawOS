#!/usr/bin/env python3
"""rom.py OUT.rom [screen]: the smallest video BIOS that Nouveau accepts. All ours, no NVIDIA code or data in it: a header, an empty
table list and a checksum. Everything Nouveau looks up in it comes back as "not there".
With "screen" it also says that the card has one HDMI socket."""
import struct, sys
SIZE = 64 * 512
r = bytearray(SIZE)
r[0:4] = b'\x55\xaa' + bytes([SIZE // 512, 0xcb])   # signature, size, "return" as the start-up code
struct.pack_into('<H', r, 0x18, 0x40)               # where the PCI header is
r[0x40:0x40 + 24] = struct.pack('<4sHHHHB3sHHBBH', b'PCIR', 0x10de, 0x1f91, 0, 24, 0, b'\0\x02\x03', SIZE // 512, 1, 0, 0x80, 0)
# the table list: name, version, header 12 bytes, entries of 6 bytes, how many
r[0x100:0x100 + 12] = b'\xff\xb8BIT\0' + struct.pack('<HBBBB', 0x0100, 12, 6, 5, 0)
r[0x10c:0x10c + 6] = struct.pack('<BBHH', ord('i'), 2, 16, 0x200)
r[0x112:0x118] = struct.pack('<BBHH', ord('P'), 2, 64, 0x220)
r[0x118:0x11e] = struct.pack('<BBHH', ord('I'), 1, 28, 0x260)     # 'I': start-up scripts, all zero: none
r[0x11e:0x124] = struct.pack('<BBHH', ord('C'), 2, 4, 0x2a0)
r[0x124:0x12a] = struct.pack('<BBHH', ord('p'), 2, 4, 0x2a8)
# 'p': programs for the card's small processors. One, number 0x85: a real card keeps its signed start-up program for the
# GSP there. Ours has the right shape and is empty, so Nouveau walks the whole way up to starting it, files and all
struct.pack_into('<I', r, 0x2a8, 0x1000)
r[0x1000:0x100a] = struct.pack('<BBBBBBI', 1, 4, 6, 1, 0x85, 0, 0x1010)
r[0x1010:0x1010 + 60] = struct.pack('<15I', 60 << 16 | 2 << 8 | 1, 0x300, 0x300, 0, 0, 0, 0x100, 0, 0, 0x100, 0x100, 0, 0x200, 0, 0)
r[0x114c:0x1158] = struct.pack('<BBBBII', 1, 4, 8, 1, 4, 0x20)     # in its data: where the orders go
struct.pack_into('<IHHIIII', r, 0x114c + 0x20, 0x50414d44, 3, 64, 0x80, 0x40, 0xc0, 0x40)
struct.pack_into('<I', r, 0x2a0, 0x2b0)             # 'C': what the four pixel clocks can do, from 27 MHz to 800..1600 MHz and down again
r[0x2b0:0x2b4] = bytes([0x50, 4, 19, 4])
for i in range(4):
    struct.pack_into('<BHHHHHHBBBBBB', r, 0x2b4 + i * 19, 0x80 + i, 27, 0, 800, 1600, 13, 54, 1, 4, 8, 255, 1, 63)
r[0x200:0x208] = bytes([4, 3, 2, 0x90, 1, 0, 0, 0])            # 'i': the version number
struct.pack_into('<I', r, 0x220 + 4, 0x280)         # 'P': speeds and voltages. Only the memory's table is there, with nothing in it
r[0x280:0x282] = bytes([0x11, 0x20])
if sys.argv[2:] == ['screen']:
    struct.pack_into('<H', r, 0x36, 0x300)          # the table of outputs: one, HDMI, on output unit 1, any of four heads
    r[0x300:0x316] = struct.pack('<BBBBHIHHHHHH', 0x41, 32, 2, 8, 0x360, 0x4edcbdcb, 0x380, 0, 0, 0, 0, 0x3a0)
    struct.pack_into('<IIII', r, 0x320, 1 << 24 | 0xf << 8 | 2, 1 << 4, 0xe, 0)
    r[0x360:0x369] = struct.pack('<BBBBBI', 0x41, 5, 1, 4, 0, 0x1f << 5 | 1)  # its "who are you" wire: number 1
    r[0x380:0x38d] = struct.pack('<BBBBBII', 0x41, 5, 1, 8, 0, 0x07 << 8 | 3, 1 << 6)  # line 3 says whether a monitor is there
    r[0x3a0:0x3a8] = struct.pack('<BBBBBBBB', 0x40, 4, 1, 4, 0x61, 0x10, 0, 0) # the socket itself
r[-1] = -sum(r) & 0xff
open(sys.argv[1], 'wb').write(r)
