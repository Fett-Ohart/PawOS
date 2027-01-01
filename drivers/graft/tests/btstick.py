"""A pretend USB Bluetooth adapter for a virtual PC, used by btworld.py. PROJECT: PawOS driver graft. LICENSE: GPL-2.0-only

QEMU brings gadgets in from elsewhere over a connection ("usbredir"); this is the other end of it, so the virtual PC sees an
ordinary adapter: commands on endpoint 0, events on 0x81, data on 0x82 and 0x02, voice on 0x83 and 0x03. Plugging it in, in QEMU's monitor:
  chardev-add socket,id=bt1,host=127.0.0.1,port=PORT
  device_add usb-redir,chardev=bt1,id=stick1
and pulling it out:  device_del stick1
STICK_IS=realtek: it says it is a Realtek RTL8821C and wants firmware first. =rtl8822c: the one in Crackio, which knows the clearer kind of voice. STICK=1: say every command and event
"""
import asyncio, hashlib, os, struct, time

HELLO, CONNECT, GONE, RESET, INTERFACES, ENDPOINTS, SET_CONFIG, GET_CONFIG, CONFIG_IS, SET_ALT, GET_ALT, ALT_IS = range(12)
ISO_START, ISO_STOP, ISO_IS, INT_START, INT_STOP, INT_IS = range(12, 18)
CANCEL, CONTROL, BULK, ISO, INTERRUPT = 21, 100, 101, 102, 103
OK, CANCELLED, STALL = 0, 1, 4
VOICE = [0, 9, 17, 25, 33, 49]  # bytes in each packet for the settings of interface 1


def endpoint(address, kind, size, interval): return struct.pack('<BBBBHB', 7, 5, address, kind, size, interval)


class Stick:
    """source and sink for Bumble's Controller; packets there are H4: one byte of kind first"""
    def __init__(self, vendor=0x1209, product=0x0001):
        self.maker = None
        if os.environ.get('STICK_IS') == 'realtek': vendor, product, self.maker = 0x0BDA, 0xC820, self.realtek
        if os.environ.get('STICK_IS') == 'rtl8822c': vendor, product, self.maker = 0x13D3, 0x3548, self.realtek
        self.lmp, self.rev, self.version = (0x8822, 0xC, 0xA) if product == 0x3548 else (0x8821, 0xC, 8)
        self.ids = vendor, product
        self.chip = self.w = None
        self.source = self.sink = self
        self.log = print
        self.counts = {}
        self.clear()
        body = struct.pack('<9B', 9, 4, 0, 0, 3, 0xE0, 1, 1, 0) + endpoint(0x81, 3, 16, 1) + endpoint(0x82, 2, 64, 0) + endpoint(0x02, 2, 64, 0)
        for i, size in enumerate(VOICE): body += struct.pack('<9B', 9, 4, 1, i, 2, 0xE0, 1, 1, 0) + endpoint(0x83, 1, size, 1) + endpoint(0x03, 1, size, 1)
        self.config = struct.pack('<BBHBBBBB', 9, 2, 9 + len(body), 2, 1, 0, 0xC0, 0) + body
        self.device = struct.pack('<BBHBBBBHHHBBBB', 18, 1, 0x200, 0xE0, 1, 1, 64, vendor, product, 0x100, 1, 2, 0, 1)

    def clear(self):
        self.alt, self.configured, self.listening, self.out = [0, 0], 1, False, b''
        self.voice_in, self.voice_out, self.voice_task = b'', b'', self.stop_voice()
        self.events, self.data, self.wants, self.end = [], [], [], False

    def realtek(self, op, data):
        """What a Realtek chip says before and while it gets its firmware. True: answered here"""
        if op == 0x1001: answer = struct.pack('<BHBHH', self.version, self.rev, self.version, 0x5D, self.lmp if not self.ready else 0x1234)
        elif op == 0xFC61: answer = {0x38: struct.pack('<H', self.lmp), 0x3A: struct.pack('<H', self.rev)}.get(data[1], b'\0\0')
        elif op == 0xFC6D: answer = b'\3' if self.lmp == 0x8822 else b'\0' # its firmware is only for that one
        elif op == 0xFC20:
            if data[0] & 0x7F == 0 and not self.firmware: self.parts = 0
            self.parts += 1; self.firmware += data[1:]; answer = data[:1]
            if data[0] & 0x80:
                self.ready = True
                self.log(f'stick: got its firmware, {len(self.firmware)} bytes in {self.parts} pieces, sha256 {hashlib.sha256(self.firmware).hexdigest()[:16]}', flush=True)
        else: return False
        self.on_packet(b'\x04\x0e' + bytes([4 + len(answer), 1]) + struct.pack('<HB', op, 0) + answer)
        return True

    # Bumble's side
    def set_packet_sink(self, chip): self.chip = chip
    def on_packet(self, p):
        if p[0] == 4: self.events.append(p[1:]); self.flow()
        elif p[0] == 2: self.data.append(p[1:]); self.flow()

    # the virtual PC's side
    def send(self, kind, number, body): 
        if self.w: self.w.write(struct.pack('<III' if kind == HELLO or not self.long else '<IIQ', kind, len(body), number) + body)
    def bulk(self, number, address, status, length, data=b''): self.send(BULK, number, struct.pack('<BBHI', address, status, length & 65535, 0) + (struct.pack('<H', length >> 16) if self.long else b'') + data)
    def note(self, *a):
        if os.environ.get('STICK'): self.log(f'{time.time() % 1000:.3f}', *a, flush=True)
    def count(self, what, n): self.counts[what] = self.counts.get(what, 0) + n

    def flow(self):
        while self.listening and self.events:
            e = self.events.pop(0)  # a last packet that is full needs an empty one after it, else the PC waits for more
            for i in range(0, len(e) + 1, 16): self.send(INTERRUPT, 0, struct.pack('<BBH', 0x81, OK, len(e[i:i + 16])) + e[i:i + 16])
            self.count('events', 1); self.note('event', e.hex())
        while self.wants and (self.data or self.end):
            number, room = self.wants.pop(0)
            if self.end: part, self.end = b'', False
            else:
                part, rest = self.data[0][:room], self.data[0][room:]
                if rest: self.data[0] = rest
                else:
                    self.data.pop(0)
                    self.end = len(part) == room and room % 64 == 0  # the PC can't tell yet that this was all
            self.bulk(number, 0x82, OK, len(part), part)
            self.count('bytes in', len(part))

    # A call. A packet each millisecond both ways, as big as the setting of interface 1 says
    voice_task = None
    def stop_voice(self):
        if self.voice_task: self.voice_task.cancel()

    async def voice(self):
        begin, sent, number, made, since = time.monotonic(), 0, 0, 0, 0
        while True:
            await asyncio.sleep(.004)
            size, call = VOICE[self.alt[1]], getattr(self.chip, 'call', None)
            while sent < (time.monotonic() - begin) * 1000:
                if not call: made, since = 0, sent
                elif size and len(self.voice_in) < size and made <= (sent - since) * (8 if call.gadget.wide else 16): # so many bytes in a thousandth
                    n = {9: 24, 17: 48, 25: 72}.get(size, 48)  # with their three bytes in front these fill three packets
                    self.voice_in += struct.pack('<HB', call.handle, n) + call.gadget.speak(n); made += n
                part, self.voice_in = self.voice_in[:size], self.voice_in[size:]
                self.send(ISO, number, struct.pack('<BBH', 0x83, OK, len(part)) + part)
                self.count('voice in', len(part)); sent += 1; number += 1

    def heard(self, data):
        self.voice_out += data; self.count('voice out', len(data)); self.count(f'packets of {len(data)}', 1)
        call = getattr(self.chip, 'call', None)
        while call and len(self.voice_out) >= 3:
            handle, n = struct.unpack_from('<HB', self.voice_out)
            if handle & 0xFFF != call.handle or not n: self.voice_out = self.voice_out[1:]; self.count('voice bytes out of step', 1); continue
            if len(self.voice_out) < 3 + n: break
            call.gadget.heard(self.voice_out[3:3 + n]); self.voice_out = self.voice_out[3 + n:]
        if not call: self.voice_out = b''

    def control(self, number, request, kind, value, index, length, data):
        status, answer = OK, b''
        if kind == 0x20 and request == 0: self.note('command', data.hex()); self.maker and self.maker(struct.unpack_from('<H', data)[0], data[3:]) or self.chip.on_packet(b'\x01' + data); self.count('commands', 1)
        elif kind & 0x80 and request == 6:
            words = {1: 'Paw Test', 2: 'Pretend Bluetooth'}
            what, which = value >> 8, value & 255
            if what == 1: answer = self.device
            elif what == 2: answer = self.config
            elif what == 3 and not which: answer = b'\x04\x03\x09\x04'
            elif what == 3 and which in words: answer = bytes([2 + 2 * len(words[which]), 3]) + words[which].encode('utf-16le')
            else: status = STALL
            answer = answer[:length]
        elif kind & 0x80 and request == 0: answer = b'\x01\x00' if kind & 31 == 0 else b'\x00\x00'
        elif kind & 0x60 or kind & 0x80: status = STALL
        self.send(CONTROL, number, struct.pack('<BBBBHHH', 0x80 if kind & 0x80 else 0, request, kind, status, value, index, len(answer) if kind & 0x80 else len(data)) + answer)

    def bulk_out(self, data):
        self.out += data; self.count('bytes out', len(data))
        while len(self.out) >= 4 and len(self.out) >= (n := 4 + struct.unpack_from('<H', self.out, 2)[0]):
            self.chip.on_packet(b'\x02' + self.out[:n]); self.out = self.out[n:]

    def show(self):
        kinds, every, where, size = [255] * 32, [0] * 32, [0] * 32, [0] * 32
        def put(address, kind, interval, interface, big):
            i = address & 15 | (16 if address & 128 else 0)
            kinds[i], every[i], where[i], size[i] = kind, interval, interface, big
        put(0, 0, 0, 0, 64); put(0x80, 0, 0, 0, 64); put(0x81, 3, 1, 0, 16); put(0x82, 2, 0, 0, 64); put(0x02, 2, 0, 0, 64)
        for a in (0x83, 0x03): put(a, 1, 1, 1, VOICE[self.alt[1]])
        self.send(ENDPOINTS, 0, bytes(kinds + every + where) + struct.pack('<32H', *size))
        self.send(INTERFACES, 0, struct.pack('<I', 2) + bytes([0, 1] + [0] * 30) + bytes([0xE0] * 2 + [0] * 30) + bytes([1] * 2 + [0] * 30) * 2)

    async def talk(self, r, w):
        self.w = w; self.long = self.ready = False; self.firmware = b''; self.clear()
        self.send(HELLO, 0, b'pawos btstick'.ljust(64, b'\0') + struct.pack('<I', 1 << 1 | 1 << 4 | 1 << 5 | 1 << 6))  # long numbers and lengths: USB 3 controllers want them
        try:
            while True:
                kind, length, number = struct.unpack('<IIQ' if self.long else '<III', await r.readexactly(16 if self.long else 12))
                b = await r.readexactly(length)
                if kind == HELLO:
                    self.long = bool(struct.unpack_from('<I', b.ljust(68, b'\0'), 64)[0] & 1 << 5)
                    self.show()
                    self.send(CONNECT, 0, struct.pack('<BBBBHHH', 1, 0xE0, 1, 1, *self.ids, 0x100))
                    self.log('stick: plugged in', flush=True)
                elif kind == CONTROL:
                    _, request, how, _, value, index, n = struct.unpack_from('<BBBBHHH', b)
                    self.control(number, request, how, value, index, n, b[10:])
                elif kind == BULK:
                    address, _, n, _ = struct.unpack_from('<BBHI', b)
                    if self.long: n += struct.unpack_from('<H', b, 8)[0] << 16
                    if address & 128: self.wants.append((number, n)); self.flow()
                    else: self.bulk_out(b[10 if self.long else 8:]); self.bulk(number, address, OK, n)
                elif kind == CANCEL:
                    if any(x == number for x, _ in self.wants):
                        self.wants = [x for x in self.wants if x[0] != number]
                        self.bulk(number, 0x82, CANCELLED, 0)
                elif kind == RESET: self.clear(); self.log('stick: reset', flush=True)
                elif kind in (SET_CONFIG, GET_CONFIG):
                    if kind == SET_CONFIG: self.configured = b[0]; self.alt = [0, 0]; self.show()
                    self.send(CONFIG_IS, number, bytes([OK, self.configured]))
                elif kind in (SET_ALT, GET_ALT):
                    if kind == SET_ALT: self.alt[b[0] & 1] = b[1]; self.show(); self.log('stick: interface', b[0], 'setting', b[1], flush=True)
                    self.send(ALT_IS, number, bytes([OK, b[0], self.alt[b[0] & 1]]))
                elif kind in (INT_START, INT_STOP):
                    self.listening = kind == INT_START; self.note('listening', self.listening)
                    self.send(INT_IS, number, bytes([OK, b[0]])); self.flow()
                elif kind in (ISO_START, ISO_STOP):
                    self.send(ISO_IS, number, bytes([OK, b[0]])); self.note('voice', b.hex(), kind == ISO_START)
                    if b[0] == 0x03 and kind == ISO_STOP: self.log('stick: voice,', self.counts, flush=True)
                    if b[0] == 0x83:
                        self.stop_voice(); self.voice_in = b''
                        self.voice_task = asyncio.ensure_future(self.voice()) if kind == ISO_START else None
                elif kind == ISO: self.heard(b[4:])
        except (asyncio.IncompleteReadError, ConnectionError): pass
        if self.w is w: self.w = None; self.stop_voice()
        for c in [*self.chip.classic_connections.values(), *self.chip.le_connections.values()]:  # out of reach for everybody
            self.chip.on_packet(b'\x01\x06\x04\x03' + struct.pack('<HB', c.handle, 8))
        self.log('stick: pulled out,', self.counts, flush=True)

    @classmethod
    async def open(cls, port):
        s = cls(); await asyncio.start_server(s.talk, '127.0.0.1', port); return s
