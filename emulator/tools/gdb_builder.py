#!/usr/bin/env python3
"""Read-only GDB observation of ARM channel-table builder (mirrors rsp_bpn flow).
Breaks at 0x8003561C (entry) and 0x80035724 (TST gate); dumps regs + mem.
NO memory writes. Usage: gdb_builder.py <seconds> (connects 127.0.0.1:1234)
"""
import socket
import struct
import sys
import time

window = int(sys.argv[1]) if len(sys.argv) > 1 else 60
BPS = [0x8003561C, 0x80035724]

s = socket.create_connection(("127.0.0.1", 1234), timeout=5)
s.settimeout(6)


def packet(payload: bytes) -> bytes:
    return b"$" + payload + b"#" + (b"%02x" % (sum(payload) & 0xFF))


def recv_reply(wait=0.2):
    time.sleep(wait)
    out = b""
    end = time.time() + 4
    while time.time() < end:
        try:
            d = s.recv(8192)
            if not d:
                break
            out += d
            end = time.time() + 0.2
        except socket.timeout:
            break
    if out:
        s.sendall(b"+")
    return out


def cmd(payload, wait=0.2):
    s.sendall(packet(payload))
    return recv_reply(wait)


def getregs():
    g = cmd(b"g")
    for p in g.split(b"$"):
        q = p.split(b"#")[0]
        try:
            raw = bytes.fromhex(q.decode())
        except Exception:
            continue
        if len(raw) >= 64:
            return struct.unpack("<16I", raw[:64])
    return None


def readmem(addr, nwords=1):
    r = cmd(b"m%x,%x" % (addr, nwords * 4))
    for p in r.split(b"$"):
        q = p.split(b"#")[0]
        if q.startswith(b"T05") or q.startswith(b"S05") or not q:
            continue
        try:
            raw = bytes.fromhex(q.decode())
        except Exception:
            continue
        if len(raw) >= 4 * nwords:
            return struct.unpack("<%dI" % nwords, raw[:4 * nwords])
    return None


time.sleep(0.5)
cmd(b"?")
for bp in BPS:
    r = cmd(f"Z0,{bp:x},4".encode())
    print(f"bp {bp:#x}: {'OK' if b'OK' in r else r[:60]}", flush=True)
s.sendall(packet(b"c"))

names = {0x8003561C: "ENTRY", 0x80035724: "TST"}
deadline = time.time() + window
hits = 0
while time.time() < deadline and hits < 60:
    out = recv_reply(0.2)
    if not out or (b"T05" not in out and b"S05" not in out):
        continue
    hits += 1
    r = getregs()
    if r:
        pc = r[15] & ~1
        line = ("[%d] %s pc=%08x r0=%08x r1=%08x r2=%08x r3=%08x r5=%08x "
                "r6=%08x r7=%08x r8=%08x lr=%08x" % (
                    hits, names.get(pc, "?"), pc, r[0], r[1], r[2], r[3],
                    r[5], r[6], r[7], r[8], r[14]))
        if r[6]:
            m = readmem(r[6] + 4, 1)
            line += " mem[r6+4]=%s" % ("0x%08x" % m[0] if m else "?")
        print(line, flush=True)
    s.sendall(packet(b"c"))

for bp in BPS:
    cmd(f"z0,{bp:x},4".encode())
s.sendall(packet(b"D"))
time.sleep(0.3)
s.close()
print("done, hits:", hits)
