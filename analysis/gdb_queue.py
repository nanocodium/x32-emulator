#!/usr/bin/env python3
"""Dump FIQ frame queue, find e0e32 entry + payload. READ-ONLY, big chunks."""
import socket
import struct
import time
import sys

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
            print("READ FAIL @ %08x" % (addr+off*4), flush=True)
            return res if res else None
        res.extend(got)
    return res

print("== queue @0x801a8f0c, 192 words (48 entries x4) ==", flush=True)
q = readmem(0x801a8f0c, 192)
if q:
    for e in range(48):
        w = q[e*4:e*4+4]
        tag = ""
        if w[1] == 0x000e0e32:
            tag = "  <== E0E32"
        print("e%02d @%08x: %08x %08x %08x %08x%s" % (e, 0x801a8f0c+e*16, w[0], w[1], w[2], w[3], tag), flush=True)
        if e >= 20 and all(x == 0 for x in w):
            # check if rest is zero
            rest = q[(e+1)*4:]
            if all(x == 0 for x in rest):
                print("... rest zero, stop", flush=True)
                break
s.close()
print("done", flush=True)
