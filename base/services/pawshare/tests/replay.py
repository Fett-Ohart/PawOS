#!/usr/bin/env python3
# PROJECT: PawOS sharing. LICENSE: GPL-2.0-or-later. PURPOSE: Somebody in between who sends things twice or changes them
# replay.py LISTEN SERVER twice|flip|plain N : passes everything on, but does that to the client's Nth encrypted message
import socket, sys, threading
l = socket.socket(); l.setsockopt(1, 2, 1); l.bind(('127.0.0.1', int(sys.argv[1]))); l.listen(1); print('ready', flush=True)
a, _ = l.accept(); b = socket.create_connection(('127.0.0.1', int(sys.argv[2])))
def whole(s, n):
    d = b''
    while len(d) < n:
        x = s.recv(n - len(d))
        if not x: raise OSError
        d += x
    return d
def back():
    try:
        while 1:
            x = b.recv(65536)
            if not x: break
            a.sendall(x)
    except OSError: pass
    print('the server hung up', flush=True); a.close()
threading.Thread(target=back).start()
n = 0
try:
    while 1:
        h = whole(a, 4); m = bytearray(whole(a, int.from_bytes(h[1:], 'big')))
        if m[:4] == b'\xfdSMB':
            n += 1
            if n == int(sys.argv[4]):
                if sys.argv[3] == 'twice': b.sendall(h + m)
                if sys.argv[3] == 'flip': m[60] ^= 1
                if sys.argv[3] == 'plain':
                    m = bytearray(b'\xfeSMB\x40\0\1\0' + b'\0' * 4 + b'\x0d\0\1\0' + b'\0' * 48 + b'\4\0\0\0'); h = len(m).to_bytes(4, 'big')
        b.sendall(h + m)
except OSError: pass
b.close()
