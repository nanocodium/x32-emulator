#!/usr/bin/env python3
"""Re-scan queue for e0e32/e0d39 entries (slots rotate). READ-ONLY."""
import socket
import struct
import time

s = socket.create_connection(("127.0.0.1", 1234), timeout=5)
s.settimeout(15)

def packet(payload: bytes) -> bytes:
    return b"$" + payload + b"#" + (b"%02x" % (sum(payload) & 0xFF))

def recv_reply():
    out = b""
    end = time.time() + 10
    while time.time() < end:
        try:
            d = s.recv(262144)
            if not d:
                break
            out += d
            if len(d) < 262144:
                end = min(end, time.time() + 0.4)
        except socket.timeout:
            break
    if out:
        try:
            s.sendall(b"+")
        except OSError:
            pass
    return out

def cmd(payload):
    s.sendall(packet(payload))
    return recv_reply()

def readmem(addr, nwords):
    res = []
    for off in range(0, nwords, 64):
        n = min(64, nwords - off)
        r = cmd(b"m%x,%x" % (addr + off*4, n*4))
        got = None
        for p in r.split(b"$"):
            q = p.split(b"#")[0]
            if not q or q.startswith(b"E") or q.startswith(b"T05") or q.startswith(b"S05"):
                continue
            try:
                raw = bytes.fromhex(q.decode())
            except Exception:
                continue
            if len(raw) >= 4*n:
                got = struct.unpack("<%dI" % n, raw[:4*n])
                break
        if got is None:
            return None
        res.extend(got)
    return res

q = readmem(0x801a8f0c, 256)
if q:
    for e in range(64):
        ptr, dsp, cnt, cfg = q[e*4:e*4+4]
        if dsp in (0x000e0e32, 0x000e0d39, 0x000e0b45, 0x000e0aa2, 0x000c088c):
            print("slot%02d @%08x: ptr=%08x dsp=%05x cnt=%03x cfg=%08x" % (
                e, 0x801a8f0c+e*16, ptr, dsp, cnt, cfg), flush=True)
# verify e0e32 buffer head
for a in (0x81d62258,):
    v = readmem(a, 4)
    print("buf %08x: %s" % (a, " ".join("%05x" % x for x in v) if v else "UNREADABLE"), flush=True)
s.close()
print("done", flush=True)
