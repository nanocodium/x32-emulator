#!/usr/bin/env python3
"""Full queue dump (no '?'): all entries, payload ptrs in heap range."""
import socket
import struct
import time

s = socket.create_connection(("127.0.0.1", 1234), timeout=5)
s.settimeout(15)

def packet(p: bytes) -> bytes:
    return b"$" + p + b"#" + (b"%02x" % (sum(p) & 0xFF))

def recv_reply(wait=10):
    out = b""
    end = time.time() + wait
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

def cmd(p):
    s.sendall(packet(p))
    return recv_reply()

def readmem(addr, nwords):
    res = []
    for off in range(0, nwords, 128):
        n = min(128, nwords - off)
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

q = readmem(0x801a8f0c, 320)
if q is None:
    print("queue unreadable", flush=True)
else:
    print("entries (nonzero):", flush=True)
    for e in range(80):
        ptr, dsp, cnt, cfg = q[e*4:e*4+4]
        if ptr or dsp or cnt or cfg:
            print("  s%02d @%08x ptr=%08x dsp=%05x cnt=%04x cfg=%08x" % (
                e, 0x801a8f0c + e*16, ptr, dsp & 0xFFFFF, cnt, cfg), flush=True)
s.close()
print("done", flush=True)
