#!/usr/bin/env python3
"""make-vfct.py OUT.aml BUS DEVICE FUNCTION: an ACPI table (VFCT) with a video BIOS of our own for pawvega. Only data tables, no program."""
import struct, sys
b = bytearray(0x4000)
b[0:3] = b'\x55\xaa' + bytes([len(b) // 512])
b[0x30:0x3a] = b' 761295520'
struct.pack_into('<H', b, 0x48, 0x100)
b[0x50:0x64] = b'12/31/26 00:00:00\0\0\0'
struct.pack_into('<HBB4s14HI', b, 0x100, 40, 2, 2, b'ATOM', 0, 0, 0x180, 0, 0x190, 0, 0, 0, 0x1043, 0x18f1, 0, 0x200, 0x300, 0, 0)
b[0x180:0x18c] = b'PAWVEGA.BIN\0'; b[0x190:0x1b0] = b'\r\nPawOS pretend Picasso\r\n\0'.ljust(32, b'\0')
b[0x2f] = 4
x = b'113-PAWVEGA-001\0PICASSO\0PCI_EXPRESS\0DDR4\0\r\nPretend\0ATOMBIOSBK-AMD VER016.001.000.000.000001\0'; b[0x3000:0x3000 + len(x)] = x; struct.pack_into('<H', b, 0x6e, 0x3000)
struct.pack_into('<HBB', b, 0x200, 4 + 2 * 81, 2, 1)
struct.pack_into('<HBB', b, 0x300, 4 + 2 * 35, 2, 1)
at = 0x400
def table(i, frev, crev, body):
    global at
    struct.pack_into('<HBB', b, at, len(body) + 4, frev, crev); b[at + 4:at + 4 + len(body)] = body
    struct.pack_into('<H', b, 0x304 + 2 * i, at); at = (at + len(body) + 4 + 15) & ~15
table(4, 3, 1, struct.pack('<6I4H4B8I', 0x01020300, 30000, 120000, 0, 0, 0x4c, 900, 0, 1200, 900, 0, 0, 0, 0, 0xf4, 0, 0, 0, 0, 0, 0, 0))
table(8, 3, 1, bytes(12) + struct.pack('<I', 10000) + bytes(200))
table(24, 3, 1, bytes(200))
table(23, 1, 1, bytes(64))
table(30, 1, 11, struct.pack('<4I11H2B', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 200, 26, 2) + bytes(900))
# the screens: a laptop panel (eDP) on the first wire, a DisplayPort socket on the second
def path(connector, encoder, tag, line): # its own little records stand behind the list of paths
    return struct.pack('<8H', connector, 0, encoder, 0, 0, 0, tag, 0), struct.pack('<8B', 1, 4, 0x90 | line, 0, 2, 4, 1 + line, 0) + b'\xff\xff', struct.pack('<2BI', 20, 6, 6) + b'\xff\xff'
paths = [path(0x3114, 0x211e, 0x02, 0), path(0x3113, 0x221e, 0x08, 1)]
extra, lst, start = b'', b'', 8 + 16 * len(paths)
for p, rec, enc in paths:
    p = bytearray(p); struct.pack_into('<H', p, 2, start + len(extra)); extra += rec; struct.pack_into('<H', p, 8, start + len(extra)); extra += enc; lst += p
table(22, 1, 4, struct.pack('<HBB', 0x0a, len(paths), 0) + lst + extra)
HPD, DDC = 0x5db5, (0x5d91, 0x5d95)
table(12, 2, 1, b''.join(struct.pack('<I4B', *x) for x in ((DDC[0], 0, 0, 0x90, 0), (DDC[1], 0, 0, 0x91, 0), (HPD, 0, 0, 1, 0), (HPD, 8, 0, 2, 0))))
table(27, 4, 1, struct.pack('<II8H4BB3xHH8B8x', 0, 60000, 4800, 4800, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 10000, 0, 1, 1, 4, 2, 2, 4, 4, 0))
table(6, 2, 1, struct.pack('<11H2BH2B', 14850, 1920, 280, 1080, 45, 88, 44, 4, 5, 0, 0, 0, 0, 0, 0, 60) + struct.pack('<6H16B', 200, 0, 0, 0, 0, 0, 1, 1, 1, 1, 125, 1, 1, 2, 0, 10, 4, 0, 0, 255, 200, 0) + bytes(32))
# the BIOS's own little programs: here each one only says "finished", because the pretend screen needs no electricity
def program(i, crev):
    global at
    struct.pack_into('<HBBH', b, at, 8, 1, crev, 0); b[at + 6] = 0x5b
    struct.pack_into('<H', b, 0x204 + 2 * i, at); at += 16
for i, crev in ((4, 5), (12, 7), (13, 1), (35, 1), (46, 1), (49, 3), (50, 3), (76, 6)): program(i, crev)
assert at <= 0x3000
b[len(b) - 1] = -sum(b) & 255
bus, dev, fn = (int(x, 0) for x in sys.argv[2:5])
body = bytes(16) + struct.pack('<II4I', 76, 0, 0, 0, 0, 0) + struct.pack('<3I4HII', bus, dev, fn, 0x1002, 0x15d8, 0x1043, 0x18f1, 0xc1, len(b)) + bytes(b)
t = bytearray(struct.pack('<4sIBB6s8sI4sI', b'VFCT', 36 + len(body), 1, 0, b'PAWOS ', b'PRETEND ', 1, b'PAW ', 1) + body)
t[9] = -sum(t) & 255
open(sys.argv[1], 'wb').write(t)
