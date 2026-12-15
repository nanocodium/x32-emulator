#!/usr/bin/env python3
"""TCP tap for emulator-private virtual AES50 links.

Forwards audio byte-for-byte while decoding auxiliary control bytes.  The S16
FPGA bridge frames each mailbox packet as little-endian:
  u32 'S16C', u16 word_count, u16 flags, then word_count u32 words.
The decoded words are also shown in the byte-oriented AES50 control-packet
layout documented by the OpenX32 project.
"""
import argparse
import socket
import struct
import threading
import time

HDR = 32
AUDIO = 6 * 48 * 4
MAGIC = 0x41353056


def u16le(b, o): return b[o] | (b[o+1] << 8)
def u32le(b, o): return struct.unpack_from('<I', b, o)[0]


def checksum_ok(pkt):
    if len(pkt) < 8:
        return False, 0
    ln = pkt[1]
    if len(pkt) < ln * 4:
        return False, 0
    header = struct.unpack_from('<I', pkt, 4)[0]
    cks = (header ^ (header >> 16)) & 0xffff
    for i in range(max(0, ln - 2)):
        w = struct.unpack_from('<I', pkt, 8 + i * 4)[0]
        cks = (cks - ((w ^ (w >> 16)) & 0xffff)) & 0xffff
    final = cks ^ 0xffff
    return pkt[2] == (final & 0xff) and pkt[3] == (final >> 8), final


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
    asc = ''.join(chr(x) if 32 <= x < 127 else '.' for x in payload[:80])
    return (f'cmd=0x{cmd:02x} len={ln}w/{total}B have={len(pkt)} ck={ck[0]} '
            f'devs(last4)={devtxt} payload_hex={payload[:64].hex()} ascii={asc!r}')


class Direction:
    def __init__(self, name, log):
        self.name = name
        self.buf = bytearray()
        self.aux = bytearray()
        self.log = log

    def feed(self, data, other):
        other.sendall(data)
        self.buf += data
        while len(self.buf) >= HDR:
            if u32le(self.buf, 0) != MAGIC:
                self.log.write(f'[{self.name}] bad magic; dropping byte\n'); self.buf.pop(0); continue
            aux_len = u32le(self.buf, 20)
            total = HDR + AUDIO + aux_len
            if len(self.buf) < total: break
            seq = u32le(self.buf, 8)
            if aux_len:
                aux = bytes(self.buf[HDR+AUDIO:total])
                self.aux += aux
                self.log.write(f'[{self.name}] audio seq={seq} aux+={aux_len} {aux.hex()}\n')
                self.parse_aux()
            del self.buf[:total]

    def parse_aux(self):
        while len(self.aux) >= 8:
            if u32le(self.aux, 0) != 0x43363153:
                self.aux.pop(0); continue
            words = self.aux[4] | (self.aux[5] << 8)
            total = 8 + words * 4
            if not words or words > 128 or total > 8 + 128 * 4:
                self.aux.pop(0); continue
            if len(self.aux) < total: return
            vals = list(struct.unpack_from('<%dI' % words, self.aux, 8))
            self.log.write(f'[{self.name}] CONTROL words={words} ' + ' '.join(f'{x:08x}' for x in vals[:24]) +
                           (' ...' if words > 24 else '') + '\n')
            self.log.write(f'[{self.name}]   ' + decode_control_packet(vals) + '\n')
            self.log.flush()
            del self.aux[:total]


def pump(src, dst, direction, alive):
    try:
        while alive[0]:
            data = src.recv(65536)
            if not data: break
            direction.feed(data, dst)
    except OSError:
        pass
    finally:
        alive[0] = False
        try: dst.shutdown(socket.SHUT_WR)
        except OSError: pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--listen', default='127.0.0.1:49440', help='stagebox-facing listen address')
    ap.add_argument('--connect', default='127.0.0.1:49431', help='X32-facing server address')
    ap.add_argument('--log', default='/tmp/aes50-tap.log')
    args = ap.parse_args()
    lhost, lport = args.listen.rsplit(':', 1)
    chost, cport = args.connect.rsplit(':', 1)
    log = open(args.log, 'w', buffering=1)
    ls = socket.socket(); ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    ls.bind((lhost, int(lport))); ls.listen(1)
    log.write(f'listening {args.listen}, connecting upstream {args.connect}\n')
    print('listening', args.listen, 'upstream', args.connect, 'log', args.log)
    while True:
        stage, addr = ls.accept()
        up = socket.create_connection((chost, int(cport)), timeout=5)
        for s in (stage, up):
            s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        log.write(f'connection stage={addr}\n')
        alive = [True]
        d_up = Direction('stage->x32', log)
        d_down = Direction('x32->stage', log)
        t1 = threading.Thread(target=pump, args=(stage, up, d_up, alive), daemon=True)
        t2 = threading.Thread(target=pump, args=(up, stage, d_down, alive), daemon=True)
        t1.start(); t2.start()
        while alive[0] and (t1.is_alive() or t2.is_alive()):
            time.sleep(.1)
        for s in (stage, up):
            try: s.close()
            except OSError: pass
        log.write('connection closed\n')


if __name__ == '__main__':
    main()
