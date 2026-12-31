#!/usr/bin/env python3
"""A pretend Bluetooth world for a virtual PC. PROJECT: PawOS driver graft. LICENSE: GPL-2.0-only

  pip install bumble          (Google's Bluetooth in Python, Apache-2.0; tried with 0.0.236)
  btworld.py PORT CONTROL [KIND...]

PORT: QEMU's serial port connects here: -serial tcp:127.0.0.1:PORT
That is a Bluetooth adapter then, and lxbtwire.sys is the driver for it. PORT can also be usb:PORT: a USB
adapter for lxbtusb.sys, see btstick.py. Around it are pretend gadgets:
  lekb lemouse    a keyboard and a mouse of the modern kind (Low Energy)
  kb mouse        the same of the older kind (Classic)
  phones          headphones (A2DP) with a microphone (HFP) that hears 600 Hz. What they are sent goes to CONTROL.sbc
                  PHONES=plain: phone quality only. PHONES=call: only they call, the PC can't find where. For the better quality:
                  touch config.h; gcc -shared -fPIC -O2 -DSBC_EXPORT= -I. -o libsbc.so sdk/lib/3rdparty/sbc/sbc*.c   and SBC_LIB=.../libsbc.so
  phone           a phone with a serial port (RFCOMM, service 00001101-...): see Phone
CONTROL: a socket for commands, one a line: "type NAME text", "move NAME dx dy buttons", "off NAME", "on NAME", "list"
"""
import asyncio, ctypes, functools, logging, math, os, struct, sys, random
from bumble import hci, lmp, core, data_types, gatt, hid, sdp, l2cap, avdtp, a2dp, avc, avrcp, rfcomm, hfp, controller as bc
from bumble.controller import Controller
from bumble.core import AdvertisingData, BT_HUMAN_INTERFACE_DEVICE_SERVICE, BT_L2CAP_PROTOCOL_ID, BT_HIDP_PROTOCOL_ID
from bumble.device import Device, DeviceConfiguration
from bumble.gatt import Characteristic, CharacteristicValue, Descriptor, Service
from bumble.host import Host
from bumble.link import LocalLink
from bumble.pairing import PairingConfig, PairingDelegate
from bumble.transport import open_transport

P = Characteristic.Properties
say = functools.partial(print, flush=True)

KEYBOARD = bytes.fromhex('05010906a101 8501 050719e029e71500250175019508 8102 95017508 8101 95067508150026ff00 0507190029ff 8100 9505750105081901290591029501750391 01c0'.replace(' ', ''))
MOUSE = bytes.fromhex('05010902a101 8502 0901a100 0509190129031500250195037501 8102 95017505 8101 05010930093109381581257f75089503 8106 c0c0'.replace(' ', ''))


class Adapter(Controller):
    """Bumble's pretend chip plus what a real one has: Classic, and looking around for Classic gadgets"""
    acl_data_packet_length = 1021
    le_acl_data_packet_length = 251
    supported_max_tx_octets = supported_max_rx_octets = 251
    eir = b''
    cod = 0

    def __init__(self, *a, **k):
        super().__init__(*a, **k)
        F = hci.LmpFeatureMask
        self.lmp_features = (F.LE_SUPPORTED_CONTROLLER | F.EXTENDED_FEATURES | F.SECURE_SIMPLE_PAIRING_CONTROLLER_SUPPORT | F.EXTENDED_INQUIRY_RESPONSE
                             | F.RSSI_WITH_INQUIRY_RESULTS | F.ENCRYPTION | F.ROLE_SWITCH | F.SIMULTANEOUS_LE_AND_BR_EDR_TO_SAME_DEVICE_CAPABLE_CONTROLLER
                             | F.SECURE_SIMPLE_PAIRING_HOST_SUPPORT | F.LE_SUPPORTED_HOST | F.SCO_LINK | F.HV2_PACKETS | F.HV3_PACKETS | F.CVSD_SYNCHRONOUS_DATA
                             | F.TRANSPARENT_SYNCHRONOUS_DATA | F.EXTENDED_SCO_LINK_EV3_PACKETS | F.ENHANCED_DATA_RATE_ESCO_2_MBPS_MODE)
        self.call = None
        self.supported_commands = {*self.supported_commands, 0x0C25, 0x0C26}  # without these Linux thinks it can't carry voice
        self.le_features &= ~hci.LeFeatureMask.LL_PRIVACY  # Bumble's chip says it can, but then doesn't act like it
        self.looking = None

    def send_hci_packet(self, p):
        """Newer chips announce Low Energy connections with a newer event, and Linux waits for that one"""
        if self.name == 'PC' and isinstance(p, hci.HCI_LE_Connection_Complete_Event):
            no = hci.Address('00:00:00:00:00:00', hci.Address.RANDOM_DEVICE_ADDRESS)
            p = hci.HCI_LE_Enhanced_Connection_Complete_Event(
                status=p.status, connection_handle=p.connection_handle, role=p.role, peer_address_type=p.peer_address_type, peer_address=p.peer_address,
                local_resolvable_private_address=no, peer_resolvable_private_address=no, connection_interval=p.connection_interval,
                peripheral_latency=p.peripheral_latency, supervision_timeout=p.supervision_timeout, central_clock_accuracy=p.central_clock_accuracy)
        if isinstance(p, hci.HCI_Authentication_Complete_Event):  # only the side that asked hears about it
            c = self.find_classic_connection_by_handle(p.connection_handle)
            if not c or not getattr(c, 'asked', False): return
            c.asked = False
        if isinstance(p, hci.HCI_Link_Key_Notification_Event): p = hci.HCI_Link_Key_Notification_Event(bd_addr=p.bd_addr, link_key=p.link_key, key_type=4)  # the kind older gadgets make
        super().send_hci_packet(p)

    # Older-style (Classic) keys, the way a real chip does it: whoever wants to be sure asks its own side for the key, then the other one's
    def key_ask(self, address): self.send_hci_packet(hci.HCI_Link_Key_Request_Event(bd_addr=address))

    def across(self, c):
        o = next((o for o in self.link.controllers if o.public_address == c.peer_address), None)
        return o, next((x for a, x in o.classic_connections.items() if a == c.self_address), None) if o else None

    def on_hci_authentication_requested_command(self, c):
        n = self.find_classic_connection_by_handle(c.connection_handle)
        self._send_hci_command_status(hci.HCI_COMMAND_STATUS_PENDING if n else hci.HCI_ErrorCode.UNKNOWN_CONNECTION_IDENTIFIER_ERROR, c.op_code)
        if n: n.asked, n.key = True, None; self.key_ask(n.peer_address)

    def key_answer(self, address, key):
        """True: this side wants to pair anew"""
        n = self.classic_connections.get(address)
        if not n: return False
        o, m = self.across(n)
        if getattr(n, 'asked', False):
            if key is None: return True
            n.key = key
            if o: asyncio.get_running_loop().call_soon(o.key_ask, n.self_address)
        elif m and getattr(m, 'asked', False):
            bad = 6 if key is None else 5 if key != m.key else 0
            if bad: say(f'{self.name}: the keys do not match')
            o.send_hci_packet(hci.HCI_Authentication_Complete_Event(status=bad, connection_handle=m.handle))
        return False

    def on_hci_link_key_request_reply_command(self, c):
        asyncio.get_running_loop().call_soon(self.key_answer, c.bd_addr, bytes(c.link_key))
        return hci.HCI_StatusAndAddressReturnParameters(status=0, bd_addr=c.bd_addr)

    def on_hci_link_key_request_negative_reply_command(self, c):
        if self.key_answer(c.bd_addr, None): return super().on_hci_link_key_request_negative_reply_command(c)
        return hci.HCI_StatusAndAddressReturnParameters(status=0, bd_addr=c.bd_addr)

    def on_hci_set_connection_encryption_command(self, c):
        n = self.find_classic_connection_by_handle(c.connection_handle)
        self._send_hci_command_status(hci.HCI_COMMAND_STATUS_PENDING if n else hci.HCI_ErrorCode.UNKNOWN_CONNECTION_IDENTIFIER_ERROR, c.op_code)
        if not n: return
        o, m = self.across(n)
        for a, x in ((self, n), (o, m)):
            if x: a.send_hci_packet(hci.HCI_Encryption_Change_Event(status=0, connection_handle=x.handle, encryption_enabled=c.encryption_enable))

    # Calls. The chip that asks gets one, voice then goes straight to the gadget: speak(n) and heard(data)
    def on_hci_read_buffer_size_command(self, c):
        return hci.HCI_Read_Buffer_Size_ReturnParameters(status=0, hc_acl_data_packet_length=self.acl_data_packet_length, hc_synchronous_data_packet_length=255,
                                                         hc_total_num_acl_data_packets=self.total_num_acl_data_packets, hc_total_num_synchronous_data_packets=8)

    def begin_call(self, c, wide):
        n = self.find_classic_connection_by_handle(struct.unpack_from('<H', bytes(c), 4)[0])
        self._send_hci_command_status(hci.HCI_COMMAND_STATUS_PENDING if n else hci.HCI_ErrorCode.UNKNOWN_CONNECTION_IDENTIFIER_ERROR, c.op_code)
        if not n: return
        o, kind = self.across(n)[0], hci.HCI_Connection_Complete_Event.LinkType.ESCO
        self.call = bc.ScoLink(handle=self.allocate_connection_handle(), link_type=kind, peer_address=n.peer_address)
        self.call.gadget = o.gadget
        self.sco_links[n.peer_address] = self.call
        o.gadget.call_begins(wide)
        self.send_hci_packet(hci.HCI_Synchronous_Connection_Complete_Event(status=0, connection_handle=self.call.handle, bd_addr=n.peer_address, link_type=kind,
                             transmission_interval=12, retransmission_window=2, rx_packet_length=60, tx_packet_length=60, air_mode=3 if wide else 2))

    def on_hci_setup_synchronous_connection_command(self, c): self.begin_call(c, bytes(c)[16] & 3 == 3)
    def on_hci_enhanced_setup_synchronous_connection_command(self, c): self.begin_call(c, bytes(c)[14] == 3)

    def on_classic_sco_disconnected(self, address, reason):
        if self.call: self.call.gadget.call_ends(); self.call = None; super().on_classic_sco_disconnected(address, reason)

    def on_hci_read_encryption_key_size_command(self, c):
        return hci.HCI_Read_Encryption_Key_Size_ReturnParameters(status=0, connection_handle=c.connection_handle, key_size=16)

    def on_hci_write_extended_inquiry_response_command(self, c):
        self.eir = bytes(c.extended_inquiry_response)
        return super().on_hci_write_extended_inquiry_response_command(c)

    def on_hci_write_class_of_device_command(self, c):
        self.cod = int(c.class_of_device)
        return super().on_hci_write_class_of_device_command(c)

    def on_hci_inquiry_command(self, c):
        self._send_hci_command_status(hci.HCI_COMMAND_STATUS_PENDING, c.op_code)
        self.looking = asyncio.ensure_future(self.look(min(c.inquiry_length, 3)))

    async def look(self, seconds):
        for _ in range(seconds):
            await asyncio.sleep(1)
            for o in list(self.link.controllers):
                if o is self or not o.classic_scan_enable & 1: continue
                self.send_hci_packet(hci.HCI_Extended_Inquiry_Result_Event(
                    num_responses=1, bd_addr=o.public_address, page_scan_repetition_mode=1, reserved=0, class_of_device=o.cod,
                    clock_offset=0, rssi=-50, extended_inquiry_response=o.eir[:240].ljust(240, b'\0')))
        self.send_hci_packet(hci.HCI_Inquiry_Complete_Event(status=0))

    def on_hci_inquiry_cancel_command(self, c):
        if self.looking: self.looking.cancel()
        return hci.HCI_StatusReturnParameters(hci.HCI_ErrorCode.SUCCESS)

    def on_hci_command(self, c):
        h = bytes(c)[4:6]
        more = {0x0C38: b'\1', 0x0C23: self.cod.to_bytes(3, 'little'), 0x0C39: b'\1\x33\x8b\x9e', 0x0C46: b'\0', 0x0C1B: b'\0\x08\x12\0', 0x0C58: b'\0', 0x0C5A: b'\0',
                0x0C0D: bytes(4), 0x0C25: b'\x60\0', 0x0C57: bytes(32), 0x0C7D: bytes(64), 0x0C2D: h + b'\0', 0x1405: h + b'\xce', 0x1408: h + b'\x10', 0x1407: h + bytes(6), 0x100B: bytes(2), 0x2007: b'\0'}.get(c.op_code)
        if more is not None: return hci.HCI_GenericReturnParameters(data=b'\0' + more)
        if isinstance(c, hci.HCI_SyncCommand) and ('_WRITE_' in c.name or '_SET_' in c.name or c.name.startswith('HCI_DELETE')):  # settings without meaning in here
            return hci.HCI_StatusReturnParameters(hci.HCI_ErrorCode.SUCCESS)
        say(f'{self.name}: chip does not know {c.name}')
        if not isinstance(c, hci.HCI_SyncCommand): return self._send_hci_command_status(hci.HCI_ErrorCode.UNKNOWN_HCI_COMMAND_ERROR, c.op_code)
        return super().on_hci_command(c)


class Air(LocalLink):
    def send_acl_data(self, sender_controller, destination_address, transport, data):
        """Bumble's own always names the made-up address as the sender, also when a connection was made with the real one"""
        c = sender_controller.le_connections.get(destination_address) if transport == core.PhysicalTransport.LE else None
        to = self.find_le_controller(destination_address) if c else None
        if not to: return super().send_acl_data(sender_controller, destination_address, transport, data)
        asyncio.get_running_loop().call_soon(to.on_link_acl_data, c.self_address, transport, data)


class Agree(PairingDelegate):
    def __init__(self, name, io): super().__init__(io); self.name = name
    async def compare_numbers(self, number, digits): say(f'{self.name}: number {number:0{digits}}'); return True
    async def get_number(self): return 123456
    async def display_number(self, number, digits): say(f'{self.name}: shows {number:0{digits}}')


class Gadget:
    def __init__(self, link, n, name):
        self.name, self.link = name, link
        self.address = f'C{n}:E2:03:04:05:0{n}'
        self.chip = Adapter(name, link=link, public_address=self.address)
        self.chip.gadget = self
        self.title = ''

    def device(self, title, classic, le, io=PairingDelegate.IoCapability.NO_OUTPUT_NO_INPUT, cod=0):
        self.title = title
        host = Host()
        host.controller = self.chip
        cfg = DeviceConfiguration(name=title, address=hci.Address(self.address), class_of_device=cod, classic_enabled=classic, le_enabled=le, keystore='JsonKeyStore:' + sys.argv[2] + '-' + self.name + '.json')
        self.d = Device(config=cfg, host=host)
        self.d.pairing_config_factory = lambda c: PairingConfig(sc=True, mitm=False, bonding=True, delegate=Agree(self.name, io))
        self.d.on('connection', lambda c: (say(f'{self.name}: connected'), c.on('disconnection', lambda r: say(f'{self.name}: disconnected {r}')), c.on('pairing', lambda *k: say(f'{self.name}: paired')), c.on('connection_encryption_change', lambda *k: say(f'{self.name}: encrypted {c.encryption}'))))
        return self.d

    async def off(self):
        for c in list(self.d.connections.values()): await c.disconnect()
        if self.d.is_advertising: await self.d.stop_advertising()
        if self.d.classic_enabled: await self.d.set_discoverable(False); await self.d.set_connectable(False)
    async def on(self): pass
    async def report(self, r, data): say(f'{self.name}: can not send reports')


class LeHid(Gadget):
    def __init__(self, link, n, name, title, look, hidmap, rid, size, io):
        super().__init__(link, n, name)
        d = self.device(title, False, True, io)
        A = Characteristic
        SAFE = A.READABLE | A.READ_REQUIRES_ENCRYPTION
        self.input = A(gatt.GATT_REPORT_CHARACTERISTIC, P.READ | P.NOTIFY, SAFE, bytes(size), [Descriptor(gatt.GATT_REPORT_REFERENCE_DESCRIPTOR, Descriptor.READABLE, bytes([rid, 1]))])
        chars = [A(gatt.GATT_PROTOCOL_MODE_CHARACTERISTIC, P.READ | P.WRITE_WITHOUT_RESPONSE, A.READABLE | A.WRITEABLE, b'\1'),
                 A(gatt.GATT_HID_INFORMATION_CHARACTERISTIC, P.READ, A.READABLE, bytes([0x11, 1, 0, 3])),
                 A(gatt.GATT_HID_CONTROL_POINT_CHARACTERISTIC, P.WRITE_WITHOUT_RESPONSE, A.WRITEABLE, CharacteristicValue(write=lambda c, v: say(f'{name}: control point {v.hex()}'))),
                 A(gatt.GATT_REPORT_MAP_CHARACTERISTIC, P.READ, SAFE, hidmap), self.input]
        if rid == 1:
            chars.append(A(gatt.GATT_REPORT_CHARACTERISTIC, P.READ | P.WRITE | P.WRITE_WITHOUT_RESPONSE, SAFE | A.WRITEABLE,
                           CharacteristicValue(read=lambda c: b'\0', write=lambda c, v: say(f'{name}: lamps {v.hex()}')),
                           [Descriptor(gatt.GATT_REPORT_REFERENCE_DESCRIPTOR, Descriptor.READABLE, bytes([rid, 2]))]))
        d.add_services([
            Service(gatt.GATT_DEVICE_INFORMATION_SERVICE, [
                A(gatt.GATT_MANUFACTURER_NAME_STRING_CHARACTERISTIC, P.READ, A.READABLE, b'Rune Paw'),
                A(gatt.GATT_PNP_ID_CHARACTERISTIC, P.READ, A.READABLE, bytes([2, 0x09, 0x12, n, 0, 0, 1]))]),
            Service(gatt.GATT_HUMAN_INTERFACE_DEVICE_SERVICE, chars),
            Service(gatt.GATT_BATTERY_SERVICE, [A(gatt.GATT_BATTERY_LEVEL_CHARACTERISTIC, P.READ | P.NOTIFY, A.READABLE, bytes([87]))])])
        self.look = look
        d.advertising_data = bytes(AdvertisingData([
            data_types.CompleteLocalName(title), data_types.IncompleteListOf16BitServiceUUIDs([gatt.GATT_HUMAN_INTERFACE_DEVICE_SERVICE]),
            (AdvertisingData.APPEARANCE, look.to_bytes(2, 'little')),
            data_types.Flags(AdvertisingData.Flags.LE_LIMITED_DISCOVERABLE_MODE | AdvertisingData.Flags.BR_EDR_NOT_SUPPORTED)]))

    async def start(self): await self.d.power_on(); await self.on()
    async def on(self): await self.d.start_advertising(auto_restart=True, own_address_type=hci.OwnAddressType.PUBLIC)
    async def report(self, r, data): self.input.value = data; await self.d.notify_subscribers(self.input)


class ClassicHid(Gadget):
    def __init__(self, link, n, name, title, cod, hidmap, sub, io):
        super().__init__(link, n, name)
        d = self.device(title, True, False, io, cod)
        E, U, T = sdp.DataElement, core.UUID.from_16_bits, sdp.ServiceAttribute
        def psm(p): return E.sequence([E.sequence([E.uuid(BT_L2CAP_PROTOCOL_ID), E.unsigned_integer_16(p)]), E.sequence([E.uuid(BT_HIDP_PROTOCOL_ID)])])
        a = [(0, E.unsigned_integer_32(0x10001)), (1, E.sequence([E.uuid(BT_HUMAN_INTERFACE_DEVICE_SERVICE)])), (4, psm(17)),
             (5, E.sequence([E.uuid(U(0x1002))])), (6, E.sequence([E.unsigned_integer_16(0x656e), E.unsigned_integer_16(0x6a), E.unsigned_integer_16(0x100)])),
             (9, E.sequence([E.sequence([E.uuid(BT_HUMAN_INTERFACE_DEVICE_SERVICE), E.unsigned_integer_16(0x101)])])), (13, E.sequence([psm(19)])),
             (0x100, E.text_string(title.encode())), (0x201, E.unsigned_integer_16(0x111)), (0x202, E.unsigned_integer_8(sub)), (0x203, E.unsigned_integer_8(33)),
             (0x204, E.boolean(True)), (0x205, E.boolean(True)), (0x206, E.sequence([E.sequence([E.unsigned_integer_8(0x22), E.text_string(hidmap)])])),
             (0x207, E.sequence([E.sequence([E.unsigned_integer_16(0x409), E.unsigned_integer_16(0x100)])])), (0x20E, E.boolean(True))]
        p = [(0, E.unsigned_integer_32(0x10002)), (1, E.sequence([E.uuid(U(0x1200))])), (0x200, E.unsigned_integer_16(0x103)), (0x201, E.unsigned_integer_16(0x1209)),
             (0x202, E.unsigned_integer_16(n)), (0x203, E.unsigned_integer_16(0x100)), (0x204, E.boolean(True)), (0x205, E.unsigned_integer_16(2))]
        d.sdp_service_records = {0x10001: [T(i, v) for i, v in a], 0x10002: [T(i, v) for i, v in p]}
        self.hid = hid.Device(d)
        self.hid.on('interrupt_data', lambda x: say(f'{name}: lamps {x.hex()}'))
        self.hid.register_set_report_cb(lambda rid, kind, size, data: (say(f'{name}: set report {rid} {bytes(data).hex()}'), hid.Device.GetSetStatus(status=hid.Device.GetSetReturn.SUCCESS))[1])
        self.peer = None
        d.on('connection', self.met)

    def met(self, c): self.peer = c.peer_address
    async def start(self):
        await self.d.power_on()
        self.d.eir = None
        await Gadget_on(self)
    async def on(self):
        """An older mouse that was paired comes back by itself: it calls the PC"""
        await Gadget_on(self)
        if self.peer:
            c = await self.d.connect(self.peer, transport=core.PhysicalTransport.BR_EDR)
            await c.authenticate(); await c.encrypt()
            await self.hid.connect_control_channel(); await self.hid.connect_interrupt_channel()
            say(f'{self.name}: called back')
    async def report(self, r, data): self.hid.send_data(bytes([r]) + data)


class Phones(Gadget):
    def __init__(self, link, n, name, out):
        super().__init__(link, n, name)
        d = self.device('Paw Beats', True, False, cod=0x240404)
        self.kind = os.environ.get('PHONES', '')
        self.sbc = ctypes.CDLL(os.environ['SBC_LIB']) if os.environ.get('SBC_LIB') and self.kind != 'plain' else None
        codecs = [hfp.AudioCodec.CVSD] + [hfp.AudioCodec.MSBC] * bool(self.sbc)
        self.hands = hfp.HfConfiguration([hfp.HfFeature.REMOTE_VOLUME_CONTROL, hfp.HfFeature.HF_INDICATORS] + [hfp.HfFeature.CODEC_NEGOTIATION] * bool(self.sbc), [hfp.HfIndicator.BATTERY_LEVEL], codecs)
        channel = rfcomm.Server(d).listen(self.talk)
        d.sdp_service_records = {0x10001: a2dp.make_audio_sink_service_sdp_records(0x10001), 0x10002: hfp.make_hf_sdp_records(0x10002, channel, self.hands)}
        if self.kind == 'call': del d.sdp_service_records[0x10002]; d.on('connection', lambda c: c.on('connection_encryption_change', lambda *k: asyncio.ensure_future(self.ring(c))))
        self.out = open(out, 'wb')
        self.count = 0

    async def start(self):
        await self.d.power_on()
        l = avdtp.Listener.for_device(self.d)
        def met(server):
            I = a2dp.SbcMediaCodecInformation
            every = I(sampling_frequency=I.SamplingFrequency(0xF), channel_mode=I.ChannelMode(0xF), block_length=I.BlockLength(0xF), subbands=I.Subbands(3), allocation_method=I.AllocationMethod(3), minimum_bitpool_value=2, maximum_bitpool_value=53)
            sink = server.add_sink(avdtp.MediaCodecCapabilities(media_type=avdtp.MediaType.AUDIO, media_codec_type=a2dp.CodecType.SBC, media_codec_information=every))
            sink.on('rtp_packet', self.sound)
            for e in ('configuration', 'open', 'start', 'suspend', 'close'): sink.on(e, lambda *k, e=e: say(f'{self.name}: {e}'))
        l.on('connection', met)
        self.remote = avrcp.Protocol()
        self.remote.listen(self.d)
        self.remote.on('connection', lambda: say(f'{self.name}: remote control connected'))
        await Gadget_on(self)
    # The microphone
    async def ring(self, c):
        await asyncio.sleep(1)
        found = await hfp.find_ag_sdp_record(c)
        say(f'{self.name}: the PC takes calls on {found}')
        self.talk(await (await rfcomm.Client(c).start()).open_dlc(found[0]))

    def talk(self, line):
        self.words = hfp.HfProtocol(line, self.hands)
        self.words.on('ag_indicator', lambda i: say(f'{self.name}: {i.indicator.value} {i.current_status}'))
        self.words.on('codec_negotiation', lambda c: say(f'{self.name}: packed as {c.name}'))
        asyncio.ensure_future(self.words.run())
        async def battery(): await asyncio.sleep(3); await self.words.execute_command('AT+BIEV=2,73'); say(f'{self.name}: told about the battery')
        asyncio.ensure_future(battery())

    def call_begins(self, wide):
        self.wide, self.rate, self.time, self.packed, self.got, self.pcm, self.turn = wide, 16000 if wide else 8000, 0, b'', b'', b'', 0
        say(f'{self.name}: a call, {"wide" if wide else "plain"}')
        if wide:
            self.pack, self.unpack = ctypes.create_string_buffer(256), ctypes.create_string_buffer(256)
            for s in (self.pack, self.unpack): self.sbc.sbc_init_msbc(s, ctypes.c_ulong(0))

    def call_ends(self):
        n = len(self.pcm) // 2
        s = struct.unpack(f'<{n}h', self.pcm[:n * 2])
        open(sys.argv[2] + '.call', 'wb').write(self.pcm)
        s = s[self.rate // 2:self.rate * 5 // 2]  # how strong these tones were, half a second after the beginning
        def tone(f): return round(2 * abs(sum(v * complex(math.cos(6.2831853 * f * i / self.rate), math.sin(6.2831853 * f * i / self.rate)) for i, v in enumerate(s))) / max(1, len(s)))
        say(f'{self.name}: the call ends, heard {n / self.rate:.1f} s,', ', '.join(f'{f} Hz: {tone(f)}' for f in (440, 600, 880, 1320)), 'loudest', max(map(abs, s), default=0))

    def speak(self, n):
        while len(self.packed) < n:
            s = struct.pack('<120h', *(int(8000 * math.sin(6.2831853 * 600 * (self.time + i) / self.rate)) for i in range(120))); self.time += 120
            if self.wide:
                out, k = ctypes.create_string_buffer(57), ctypes.c_ssize_t()
                self.sbc.sbc_encode(self.pack, s, ctypes.c_size_t(240), out, ctypes.c_size_t(57), ctypes.byref(k))
                s = bytes([1, (8, 0x38, 0xC8, 0xF8)[self.turn & 3]]) + out.raw + b'\0'; self.turn += 1
            self.packed += s
        part, self.packed = self.packed[:n], self.packed[n:]
        return part

    def heard(self, data):
        self.got += data
        if not self.wide: self.pcm, self.got = self.pcm + self.got, b''; return
        while len(self.got) >= 60:
            if self.got[0] != 1 or self.got[2] != 0xAD: self.got = self.got[1:]; continue
            out, k = ctypes.create_string_buffer(240), ctypes.c_size_t()
            self.sbc.sbc_decode(self.unpack, self.got[2:59], ctypes.c_size_t(57), out, ctypes.c_size_t(240), ctypes.byref(k))
            self.pcm += out.raw; self.got = self.got[60:]

    async def on(self): await Gadget_on(self)
    async def press(self, what):
        k = avc.PassThroughFrame.OperationId[what.upper()]
        for down in (True, False): say(f'{self.name}: {what} {down}: {(await self.remote.send_key_event(k, down)).response}'); await asyncio.sleep(.1)
    def sound(self, p):
        self.out.write(p.payload[1:]); self.out.flush()
        self.count += 1
        if self.count % 200 == 1: say(f'{self.name}: {self.count} sound packets')


class Phone(Gadget):
    """Sends every line back in capitals. "big N": N bytes, counted up. "sum N": adds up the N bytes that follow"""
    SERIAL, OFFER = core.UUID('00001101-0000-1000-8000-00805F9B34FB'), core.UUID('11223344-5566-7788-99AA-BBCCDDEEFF00')

    def __init__(self, link, n, name):
        super().__init__(link, n, name)
        d = self.device('Paw Phone', True, False, cod=0x5A020C)
        self.peer = None
        d.on('connection', lambda c: setattr(self, 'peer', c.peer_address))
        s = rfcomm.Server(d)
        n = s.listen(self.met, 7)
        r = rfcomm.make_service_sdp_records(0x10001, n, self.SERIAL)
        r.append(sdp.ServiceAttribute(0x100, sdp.DataElement.text_string(b'Paw Port')))
        d.sdp_service_records = {0x10001: r}

    def met(self, line):
        say(f'{self.name}: somebody called')
        have, left, total = b'', 0, 0
        def got(data):
            nonlocal have, left, total
            while data:
                if left:
                    k = min(left, len(data)); total += sum(data[:k]); left -= k; data = data[k:]
                    if not left: line.write(b'sum %d\n' % total)
                    continue
                a, nl, data = data.partition(b'\n')
                have += a
                if not nl: return
                w = have.split(); have = b''
                if w[:1] == [b'big']: line.write(bytes(i & 255 for i in range(int(w[1]))))
                elif w[:1] == [b'sum']: left, total = int(w[1]), 0
                elif w[:1] == [b'bye']: asyncio.ensure_future(line.disconnect())
                else: line.write(b' '.join(w).upper() + b'\n')
        line.sink = got
        line.on('close', lambda: say(f'{self.name}: hung up'))

    async def press(self, what):
        """"press phone hello": calls the service OFFER of the PC and says hello"""
        c = next(iter(self.d.connections.values()), None) or await self.d.connect(self.peer, transport=core.PhysicalTransport.BR_EDR)
        n = await rfcomm.find_rfcomm_channel_with_uuid(c, self.OFFER)
        say(f'{self.name}: the PC offers it on channel {n}')
        if not n: return
        client = rfcomm.Client(c)
        m = await client.start()
        line = await m.open_dlc(n)
        line.sink = lambda data: say(f'{self.name}: the PC says {data}')
        line.on('close', lambda: say(f'{self.name}: the PC hung up'))
        line.write(what.encode() + b'\n')

    async def start(self): await self.d.power_on(); await Gadget_on(self)
    async def on(self): await Gadget_on(self)


async def Gadget_on(g): await g.d.set_discoverable(True); await g.d.set_connectable(True)

KEYS = {' ': (0, 0x2c), '\n': (0, 0x28), '-': (0, 0x2d), '.': (0, 0x37), ',': (0, 0x36), '/': (0, 0x38), '\\': (0, 0x31), ':': (2, 0x33), '!': (2, 0x1e)}
def key(c):
    if c.isalpha(): return (2 if c.isupper() else 0, 4 + ord(c.lower()) - 97)
    if c.isdigit(): return (0, 0x27 if c == '0' else 0x1e + int(c) - 1)
    return KEYS[c]


async def command(world, line):
    w = line.split(' ', 2)
    if w[0] == 'list': return ' '.join(world)
    g = world[w[1]]
    if w[0] == 'type':
        for c in w[2].replace('|', '\n'):
            m, k = key(c)
            await g.report(1, bytes([m, 0, k, 0, 0, 0, 0, 0])); await asyncio.sleep(.03)
            await g.report(1, bytes(8)); await asyncio.sleep(.03)
    elif w[0] == 'hold': m, k = key(w[2]); await g.report(1, bytes([m, 0, k, 0, 0, 0, 0, 0]))
    elif w[0] == 'move':
        x, y, b = (int(i) for i in (w[2] + ' 0').split()[:3])
        await g.report(2, bytes([b, x & 255, y & 255, 0]))
    elif w[0] == 'press': await g.press(w[2])
    elif w[0] == 'off': await g.off()
    elif w[0] == 'on': await g.on()
    else: return '?'
    return 'ok'


async def main():
    port, control, *kinds = sys.argv[1:]
    IO = PairingDelegate.IoCapability
    logging.basicConfig(level=os.environ.get('LOG', 'WARNING'), stream=sys.stdout)
    link = Air()
    world = {}
    for i, k in enumerate(kinds or ['lekb', 'lemouse', 'mouse', 'kb', 'phones'], 1):
        world[k] = {'lekb': lambda: LeHid(link, i, k, 'Paw Keys', 0x3C1, KEYBOARD, 1, 8, IO.NO_OUTPUT_NO_INPUT),
                    'lekbpass': lambda: LeHid(link, i, k, 'Paw Keys with code', 0x3C1, KEYBOARD, 1, 8, IO.KEYBOARD_INPUT_ONLY),
                    'lemouse': lambda: LeHid(link, i, k, 'Paw Mouse', 0x3C2, MOUSE, 2, 4, IO.NO_OUTPUT_NO_INPUT),
                    'kb': lambda: ClassicHid(link, i, k, 'Old Keys', 0x2540, KEYBOARD, 0x40, IO.NO_OUTPUT_NO_INPUT),
                    'mouse': lambda: ClassicHid(link, i, k, 'Old Mouse', 0x2580, MOUSE, 0x80, IO.NO_OUTPUT_NO_INPUT),
                    'phones': lambda: Phones(link, i, k, control + '.sbc'),
                    'phone': lambda: Phone(link, i, k)}[k]()
        await world[k].start()

    async def ask(r, w):
        while line := (await r.readline()).decode().strip('\r\n'):
            try: a = await command(world, line)
            except Exception as e: a = f'{type(e).__name__}: {e}'
            w.write((str(a) + '\n').encode()); await w.drain()
        w.close()
    if os.path.exists(control): os.remove(control)
    await asyncio.start_unix_server(ask, control)

    if port.startswith('usb:'):
        from btstick import Stick
        t = await Stick.open(int(port[4:]))
    else: t = await open_transport(f'tcp-server:127.0.0.1:{port}')
    pc = Adapter('PC', host_source=t.source, host_sink=t.sink, link=link, public_address='00:1B:DC:11:22:33')
    say('ready:', ' '.join(world))
    await asyncio.get_running_loop().create_future()

asyncio.run(main())
