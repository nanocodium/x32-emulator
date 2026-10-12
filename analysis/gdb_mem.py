#!/usr/bin/env python3
"""GDB memory recon: read FIQ state/ring, hunt e0e32 payload in ARM RAM.
Usage: gdb_mem.py
Connects 127.0.0.1:1234. READ-ONLY (m packets only).
"""
import socket
import struct
import sys
import time

s = socket.create_connection(("127.0.0.1", 1234), timeout=5)
s.settimeout(8)


def packet(payload: bytes) -> bytes:
    return b"$" + payload + b"#" + (b"%02x" % (sum(payload) & 0xFF))


def recv_reply():
    out = b""
    end = time.time() + 6
    while time.time() < end:
        try:
            d = s.recv(16384)
            if not d:
                break
            out += d
            end = time.time() + 0.3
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
    r = cmd(b"m%x,%x" % (addr, nwords * 4))
    for p in r.split(b"$"):
        q = p.split(b"#")[0]
        if q.startswith(b"T05") or q.startswith(b"S05") or q.startswith(b"E") or not q:
            continue
        try:
            raw = bytes.fromhex(q.decode())
        except Exception:
            continue
        if len(raw) >= 4 * nwords:
            return struct.unpack("<%dI" % nwords, raw[:4 * nwords])
    return None


print("== FIQ state area ==", flush=True)
for a in (0x80000220, 0x80000228, 0x800000D4, 0x800000D0):
    v = readmem(a, 8)
    print("%08x: %s" % (a, " ".join("%08x" % x for x in v) if v else "UNREADABLE"), flush=True)

print("== descriptor table 0x8014B438 ==", flush=True)
v = readmem(0x8014B438, 16)
print(" ".join("%08x" % x for x in v) if v else "UNREADABLE", flush=True)
s.close()
print("done", flush=True)
