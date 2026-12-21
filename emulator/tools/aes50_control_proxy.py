#!/usr/bin/env python3
"""Virtual AES50 control-plane proxy/tap.

The emulator's data plane already carries 48-channel audio.  This proxy sits in
that byte stream, preserves audio bit-for-bit, decodes auxiliary control bytes,
and can inject correctly checksummed AES50 control packets toward a stagebox.
It is intentionally useful both as a development tap and as the first X32-side
control-plane implementation while the original X32 firmware's internal AES50
manager is being reverse engineered.
"""
import argparse
import math
import socket
import struct
from collections import deque
import threading
import time

HDR = 32
AUDIO = 6 * 48 * 4
MAGIC = 0x41353056
S16C = 0x43363153
MAXAUX = 96


def put_u16le(b, o, v):
    b[o] = v & 0xff
    b[o+1] = (v >> 8) & 0xff

def put_u32le(b, o, v):
    b[o:o+4] = struct.pack('<I', v & 0xffffffff)

def u32le(b, o):
    return struct.unpack_from('<I', b, o)[0]


def checksum_packet(pkt):
    """Correct AES50 checksum for a complete mutable byte packet."""
    ln = pkt[1]
    header = struct.unpack_from('<I', pkt, 4)[0]
    cks = (header ^ (header >> 16)) & 0xffff
    for i in range(max(0, ln - 2)):
        w = struct.unpack_from('<I', pkt, 8 + i * 4)[0]
        cks = (cks - ((w ^ (w >> 16)) & 0xffff)) & 0xffff
    final = cks ^ 0xffff
    pkt[2] = final & 0xff
    pkt[3] = final >> 8


def checksum_ok(pkt):
    if len(pkt) < 8 or len(pkt) < pkt[1] * 4:
        return False, 0
    tmp = bytearray(pkt[:pkt[1] * 4])
    got = tmp[2] | (tmp[3] << 8)
    tmp[2] = tmp[3] = 0
    checksum_packet(tmp)
    final = tmp[2] | (tmp[3] << 8)
    return got == final, final


def packet_header(cmd, words, device=b'C', chain=(0x20, 0x20, 0x20)):
    pkt = bytearray(words * 4)
    pkt[0] = cmd
    pkt[1] = words
    pkt[4] = max(0x20, chain[0])
    pkt[5] = max(0x20, chain[1])
    pkt[6] = max(0x20, chain[2])
    pkt[7] = device[0]
    return pkt


def make_device_type(device=b'C', headamp_groups=('0', '0', '0', '0', '0', '0')):
    pkt = packet_header(0x05, 4, device)
    for i, c in enumerate(headamp_groups[:6]):
        pkt[8+i] = ord(c)
    for i in range(len(headamp_groups), 6):
        pkt[8+i] = 0x20
    pkt[14] = pkt[15] = 0
    checksum_packet(pkt)
    return bytes(pkt)


def make_names(device=b'C', name='X32', channel_names=None):
    pkt = packet_header(0x10, 102, device)
    nb = name.encode('ascii', errors='replace')[:15]
    pkt[8:8+len(nb)] = nb
    pkt[24] = 0x02
    if channel_names is None:
        channel_names = ['IN %d' % (i + 1) for i in range(48)]
    for i in range(48):
        nm = channel_names[i].encode('ascii', errors='replace')[:7]
        off = 25 + i * 8
        pkt[off:off+len(nm)] = nm
        if off + 7 < len(pkt):
            pkt[off+7] = 0x02
    pkt[407] = 0x0a
    checksum_packet(pkt)
    return bytes(pkt)


def gain_to_index(gain_norm):
    # X32 remote-headamp normalized values are discrete hardware positions.
    # The genuine S16 protocol carries 0..19; clamp rather than invent values.
    try:
        v = float(gain_norm)
    except Exception:
        v = 0.0
    if not math.isfinite(v):
        v = 0.0
    # X32's remote-headamp OSC value is a normalized 0..1 control with
    # 145 uniform steps over the generic -12..+60 dB headamp range.  The S16
    # hardware positions are -2.5 + 2.5*n dB for n=0..19, so translate through
    # actual dB and clamp to the S16's physically available positions.
    v = max(0.0, min(1.0, float(v)))
    step = int(round(v * 144.0))
    db = -12.0 + step * 0.5
    return max(0, min(19, int(round((db + 2.5) / 2.5))))


def make_headamp(device=b'C', gains=None, phantom=None, gain_indices=None):
    """Make command 1 (60 bytes).  gain_indices are hardware 0..19 positions."""
    pkt = packet_header(0x01, 15, device)
    if gain_indices is None:
        gain_indices = [gain_to_index(v) for v in (gains or [0.0] * 48)]
    if phantom is None:
        phantom = [0] * 48
    for i in range(48):
        v = int(gain_indices[i]) if i < len(gain_indices) else 0
        v = max(0, min(19, v))
        if i < len(phantom) and phantom[i]:
            v |= 0x80
        pkt[8+i] = v
    checksum_packet(pkt)
    return bytes(pkt)


def wrap_s16c(packet):
    assert len(packet) % 4 == 0
    words = [struct.unpack_from('<I', packet, i)[0] for i in range(0, len(packet), 4)]
    out = bytearray(8 + len(packet))
    put_u32le(out, 0, S16C)
    put_u16le(out, 4, len(words))
    out[6] = out[7] = 0
    out[8:] = packet
    return bytes(out)


def decode_control_packet(words):
    pkt = b''.join(struct.pack('<I', w & 0xffffffff) for w in words)
    if len(pkt) < 8:
        return 'short packet'
    cmd, ln = pkt[0], pkt[1]
    total = ln * 4
    have = len(pkt) >= total
    ck = checksum_ok(pkt) if have else (False, 0)
    devs = [pkt[7], pkt[6], pkt[5], pkt[4]]
    devtxt = '/'.join(chr(x) if 32 <= x < 127 else '.' for x in devs)
    payload = pkt[8:total if have else len(pkt)]
    asc = ''.join(chr(x) if 32 <= x < 127 else '.' for x in payload[:100])
    extra = ''
    if cmd == 1 and len(payload) >= 48:
        extra = ' ha0-15=' + ','.join('%02x' % x for x in payload[:16])
    elif cmd == 5:
        extra = ' caps=' + repr(payload[:6])
    return (f'cmd=0x{cmd:02x} len={ln}w/{total}B have={len(pkt)} ck={ck[0]}/{ck[1]:04x} '
            f'devs(last4)={devtxt}{extra} payload_hex={payload[:64].hex()} ascii={asc!r}')


def osc_string(s):
    b = s.encode() + b'\0'
    return b + b'\0' * ((4 - len(b) % 4) % 4)


def osc_message(addr, *args):
    tags = ','
    payload = b''
    for a in args:
        if isinstance(a, float):
            tags += 'f'; payload += struct.pack('>f', a)
        elif isinstance(a, int):
            tags += 'i'; payload += struct.pack('>i', a)
        else:
            tags += 's'; payload += osc_string(str(a))
    return osc_string(addr) + osc_string(tags) + payload


def osc_decode(pkt):
    try:
        e = pkt.find(b'\0')
        addr = pkt[:e].decode(errors='replace')
        pos = (e + 4) & ~3
        te = pkt.find(b'\0', pos)
        tags = pkt[pos:te].decode(errors='replace')
        pos = (te + 4) & ~3
        vals = []
        for t in tags[1:]:
            if t == 'f':
                vals.append(struct.unpack('>f', pkt[pos:pos+4])[0]); pos += 4
            elif t == 'i':
                vals.append(struct.unpack('>i', pkt[pos:pos+4])[0]); pos += 4
            elif t == 's':
                z = pkt.find(b'\0', pos)
                vals.append(pkt[pos:z].decode(errors='replace'))
                pos = (z + 4) & ~3
        return addr, vals
    except Exception:
        return None, []


class OscHeadampPoller(threading.Thread):
    """Poll X32 OSC remote AES50-A headamps 32..47 into command-1 packets."""
    def __init__(self, host, port, inject, log, channels=16, interval=.12):
        super().__init__(daemon=True)
        self.addr = (host, port)
        self.inject = inject
        self.log = log
        self.channels = channels
        self.interval = interval
        self.stopflag = threading.Event()
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.settimeout(.08)
        self.gains = [0.0] * 48
        self.phantom = [0] * 48
        self.have = [False] * self.channels
        self.last_sent = None
        self.ok_queries = 0

    def stop(self):
        self.stopflag.set()

    def query(self, path):
        self.sock.sendto(osc_message(path), self.addr)
        end = time.time() + .075
        while time.time() < end:
            try:
                pkt, _ = self.sock.recvfrom(4096)
            except socket.timeout:
                break
            a, vals = osc_decode(pkt)
            if a == path and vals:
                return vals[0]
        return None

    def run(self):
        while not self.stopflag.is_set():
            changed = False
            for i in range(self.channels):
                logical = 32 + i
                g = self.query(f'/headamp/{logical:03d}/gain')
                if g is not None:
                    self.ok_queries += 1
                    if abs(float(g) - self.gains[i]) > 1e-6:
                        self.gains[i] = float(g); changed = True
                    self.have[i] = True
                p = self.query(f'/headamp/{logical:03d}/phantom')
                if p is not None:
                    pv = 1 if int(p) else 0
                    if pv != self.phantom[i]:
                        self.phantom[i] = pv; changed = True
            now = time.time()
            # AES50 headamp messages are idempotent state snapshots.  Send on
            # change and as a slow keepalive so a freshly booted stagebox syncs.
            if changed or self.last_sent is None or now - self.last_sent > 1.0:
                pkt = make_headamp(b'C', gains=self.gains, phantom=self.phantom)
                self.inject.write(wrap_s16c(pkt))
                self.last_sent = now
                self.log.write(f'[ctrl] OSC headamp snapshot sent gains0-15={self.gains[:16]} ph={self.phantom[:16]} queries={self.ok_queries}\n')
                self.log.flush()
            time.sleep(self.interval)


class Injector:
    # Packet-aware transmit scheduler.  Whole private control frames are queued;
    # a new frame may start only after the stagebox MCU has had enough AES50
    # audio-frame periods to drain the FPGA's two receive mailboxes.
    def __init__(self, frame_gap=300):
        self.mu = threading.Lock()
        self.queue = deque()
        self.current = bytearray()
        self.frame_gap = frame_gap
        self.last_start_seq = None
    def write(self, data):
        with self.mu:
            self.queue.append(bytes(data))
    def clear(self):
        with self.mu:
            self.queue.clear()
            self.current.clear()
            self.last_start_seq = None
    def take(self, n, seq=None):
        with self.mu:
            if not self.current:
                if not self.queue:
                    return b''
                start_ok = self.last_start_seq is None
                if not start_ok and seq is not None:
                    start_ok = ((seq - self.last_start_seq) & 0xffffffff) >= self.frame_gap
                if not start_ok:
                    return b''
                self.current = bytearray(self.queue.popleft())
                self.last_start_seq = seq
            out = bytes(self.current[:n])
            del self.current[:n]
            return out
    def pending(self):
        with self.mu:
            return len(self.current) + sum(len(x) for x in self.queue)


class Direction:
    def __init__(self, name, log, injector=None):
        self.name = name
        self.buf = bytearray()
        self.aux = bytearray()
        self.log = log
        self.injector = injector

    def feed(self, data, other):
        self.buf += data
        out = bytearray()
        while len(self.buf) >= HDR:
            if u32le(self.buf, 0) != MAGIC:
                self.log.write(f'[{self.name}] bad magic; dropping byte\n')
                self.buf.pop(0)
                continue
            aux_len = u32le(self.buf, 20)
            if aux_len > MAXAUX:
                self.buf.pop(0)
                continue
            total = HDR + AUDIO + aux_len
            if len(self.buf) < total:
                break
            seq = u32le(self.buf, 8)
            aux = bytes(self.buf[HDR+AUDIO:total])
            del self.buf[:total]
            if aux:
                self.aux += aux
                self.log.write(f'[{self.name}] audio seq={seq} aux+={aux_len} {aux.hex()}\n')
                self.parse_aux()
            inject = b''
            if self.injector is not None and aux_len < MAXAUX:
                inject = self.injector.take(min(MAXAUX - aux_len, 65536), seq)
            if inject:
                pkt = bytearray(self.buf[:0])
                hdr = bytearray(HDR)
                # Reconstruct the header from the just-consumed bytes is not
                # possible after deletion, so feed() stores it before deletion.
                # This branch is replaced below by process_packet().
                raise AssertionError('internal')
            # process_packet normally appends; this path only handles no-inject.
            out += self.last_packet
        if self.injector is not None:
            # Reparse from scratch in a conservative packet-preserving pass.  The
            # first pass above is bypassed by restart_feed(); see feed() caller.
            pass
        if out:
            other.sendall(out)
        else:
            other.sendall(data)

    def parse_aux(self):
        while len(self.aux) >= 8:
            if u32le(self.aux, 0) != S16C:
                self.aux.pop(0)
                continue
            words = self.aux[4] | (self.aux[5] << 8)
            total = 8 + words * 4
            if not words or words > 128:
                self.aux.pop(0)
                continue
            if len(self.aux) < total:
                return
            vals = list(struct.unpack_from('<%dI' % words, self.aux, 8))
            self.log.write(f'[{self.name}] CONTROL words={words} ' + ' '.join(f'{x:08x}' for x in vals[:24]) +
                           (' ...' if words > 24 else '') + '\n')
            self.log.write(f'[{self.name}]   ' + decode_control_packet(vals) + '\n')
            self.log.flush()
            del self.aux[:total]


class TransformDirection(Direction):
    """Correct streaming implementation used for both directions."""
    def feed(self, data, other):
        self.buf += data
        out = bytearray()
        while len(self.buf) >= HDR:
            if u32le(self.buf, 0) != MAGIC:
                self.log.write(f'[{self.name}] bad magic; dropping byte\n')
                self.buf.pop(0)
                continue
            aux_len = u32le(self.buf, 20)
            if aux_len > MAXAUX:
                self.buf.pop(0)
                continue
            total = HDR + AUDIO + aux_len
            if len(self.buf) < total:
                break
            raw = bytes(self.buf[:total])
            del self.buf[:total]
            seq = u32le(raw, 8)
            aux = raw[HDR+AUDIO:total]
            if aux:
                self.aux += aux
                self.log.write(f'[{self.name}] audio seq={seq} aux+={aux_len} {aux.hex()}\n')
                self.parse_aux()
            if self.injector is not None and aux_len < MAXAUX:
                add = self.injector.take(min(MAXAUX - aux_len, 65536), seq)
                if add:
                    hdr = bytearray(raw[:HDR])
                    put_u32le(hdr, 20, aux_len + len(add))
                    raw = bytes(hdr) + raw[HDR:HDR+AUDIO] + aux + add
                    self.log.write(f'[{self.name}] injected {len(add)} aux bytes into seq={seq}\n')
                    self.log.flush()
            out += raw
        if out:
            other.sendall(out)


def pump(src, dst, direction, alive):
    try:
        while alive[0]:
            data = src.recv(65536)
            if not data:
                break
            direction.feed(data, dst)
    except OSError:
        pass
    finally:
        alive[0] = False
        try:
            dst.shutdown(socket.SHUT_WR)
        except OSError:
            pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--listen', default='127.0.0.1:49440', help='stagebox-facing listen address')
    ap.add_argument('--connect', default='127.0.0.1:49431', help='X32-facing server address')
    ap.add_argument('--log', default='/tmp/aes50-tap.log')
    ap.add_argument('--device', default='C', help='X32 device character (C=X32 full size)')
    ap.add_argument('--osc', help='host:port for X32 OSC remote-headamp polling')
    ap.add_argument('--osc-channels', type=int, default=16)
    ap.add_argument('--test-gain-index', type=int, help='send a test headamp command with channel 1 at this 0..19 index')
    args = ap.parse_args()
    lhost, lport = args.listen.rsplit(':', 1)
    chost, cport = args.connect.rsplit(':', 1)
    log = open(args.log, 'w', buffering=1)
    injector = Injector()
    device = args.device.encode()[:1] or b'C'

    # Identify the console on the AES50 control network.  The genuine S16
    # FPGA exposes only two receive mailboxes, so control packets must be
    # paced; bursting type+names+headamp back-to-back causes the third packet
    # to be dropped before the MCU can drain the mailbox.
    def initial_identity():
        injector.write(wrap_s16c(make_device_type(device, ('0',) * 6)))
        time.sleep(.35)
        injector.write(wrap_s16c(make_names(device, 'X32')))
        time.sleep(.35)
        if args.test_gain_index is not None:
            gains = [0] * 48
            gains[0] = args.test_gain_index
            injector.write(wrap_s16c(make_headamp(device, gain_indices=gains)))
    def periodic_identity():
        while True:
            time.sleep(2.0)
            injector.write(wrap_s16c(make_device_type(device, ('0',) * 6)))
    identity_started = threading.Event()

    oscpoller = None
    if args.osc:
        oh, op = args.osc.rsplit(':', 1)
        oscpoller = OscHeadampPoller(oh, int(op), injector, log, args.osc_channels)
        oscpoller.start()

    ls = socket.socket()
    ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    ls.bind((lhost, int(lport)))
    ls.listen(1)
    log.write(f'listening {args.listen}, connecting upstream {args.connect}\n')
    print('listening', args.listen, 'upstream', args.connect, 'log', args.log)
    try:
        while True:
            stage, addr = ls.accept()
            up = socket.create_connection((chost, int(cport)), timeout=5)
            for s in (stage, up):
                s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            log.write(f'connection stage={addr}\n')
            # Do not queue control traffic before a cable/peer exists.  Start
            # identity pacing only now; otherwise all startup packets accumulate
            # in the injector while the X32 is still booting and arrive as one
            # burst that overruns the S16 FPGA's two receive mailboxes.
            injector.clear()
            threading.Thread(target=initial_identity, daemon=True).start()
            if not identity_started.is_set():
                identity_started.set()
                threading.Thread(target=periodic_identity, daemon=True).start()
            alive = [True]
            d_up = TransformDirection('stage->x32', log, None)
            d_down = TransformDirection('x32->stage', log, injector)
            t1 = threading.Thread(target=pump, args=(stage, up, d_up, alive), daemon=True)
            t2 = threading.Thread(target=pump, args=(up, stage, d_down, alive), daemon=True)
            t1.start(); t2.start()
            while alive[0] and (t1.is_alive() or t2.is_alive()):
                time.sleep(.1)
            for s in (stage, up):
                try:
                    s.close()
                except OSError:
                    pass
            log.write('connection closed\n')
    finally:
        if oscpoller:
            oscpoller.stop()


if __name__ == '__main__':
    main()
