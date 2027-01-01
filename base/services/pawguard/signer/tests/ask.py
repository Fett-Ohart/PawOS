#!/usr/bin/env python3
"""Writes the question that pawguard.exe would ask about a signed program: ask.py program question"""
import hashlib
import struct
import sys

data = open(sys.argv[1], 'rb').read()
pe = struct.unpack_from('<I', data, 60)[0]
assert data[:2] == b'MZ' and data[pe:pe + 4] == b'PE\0\0', 'not a program'
checksum = pe + 24 + 64
directory = pe + 24 + (112 if struct.unpack_from('<H', data, pe + 24)[0] == 0x20B else 96) + 32
start = struct.unpack_from('<I', data, directory)[0]
if not start:
    sys.exit(sys.argv[1] + ': not signed')
body = data[:checksum] + data[checksum + 4:directory] + data[directory + 8:start]
size = struct.unpack_from('<I', data, start)[0]
message = data[start + 8:start + size]
with open(sys.argv[2], 'wb') as out:
    out.write(struct.pack('<II', 0x31475350, len(message)))
    out.write(hashlib.sha1(body).digest() + hashlib.sha256(body).digest() + message)
