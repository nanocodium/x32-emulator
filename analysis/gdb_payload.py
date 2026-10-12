#!/usr/bin/env python3
"""Read e0e32 payload buffer + queue entry. READ-ONLY."""
import socket
import struct
import time

s = socket.create_connection(("127.0.0.1", 1234), timeout=5)
s.settimeout(12)

def packet(payload: bytes) -> bytes:
    return b"$" + payload + b"#" + (b"%02x" % (sum(payload) & 0xFF))

def recv_reply():
    out = b""
    end = time.time() + 8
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
    r = cmd(b"m%x,%x" % (addr, nwords * 4))
    for p in r.split(b"$"):
        q = p.split(b"#")[0]
        if not q or q.startswith(b"E") or q.startswith(b"T05") or q.startswith(b"S05"):
            continue
        try:
            raw = bytes.fromhex(q.decode())
        except Exception:
            continue
        if len(raw) >= 4 * nwords:
            return struct.unpack("<%dI" % nwords, raw[:4 * nwords])
    return None

print("queue e19 @801a90fc:", " ".join("%08x" % x for x in readmem(0x801a90fc, 4)), flush=True)
print("queue e04 @801a8f4c:", " ".join("%08x" % x for x in readmem(0x801a8f4c, 4)), flush=True)
pb = readmem(0x81d62258, 12)
print("payload 81d62258:", " ".join("%05x" % x for x in pb) if pb else "UNREADABLE", flush=True)
pb2 = readmem(0x81d61e44, 8)
print("e0d39buf 81d61e44+0x47*4:", " ".join("%05x" % x for x in (readmem(0x81d61e44 + 0x47*4, 8) or [])), flush=True)
s.close()
print("done", flush=True)
