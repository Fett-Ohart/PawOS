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
b[len(b) - 1] = -sum(b) & 255
bus, dev, fn = (int(x, 0) for x in sys.argv[2:5])
body = bytes(16) + struct.pack('<II4I', 76, 0, 0, 0, 0, 0) + struct.pack('<3I4HII', bus, dev, fn, 0x1002, 0x15d8, 0x1043, 0x18f1, 0xc1, len(b)) + bytes(b)
t = bytearray(struct.pack('<4sIBB6s8sI4sI', b'VFCT', 36 + len(body), 1, 0, b'PAWOS ', b'PRETEND ', 1, b'PAW ', 1) + body)
t[9] = -sum(t) & 255
open(sys.argv[1], 'wb').write(t)
