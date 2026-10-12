#!/usr/bin/env python3
"""Health check: status, pc if halted, payload x3 polls. No watchpoints."""
import socket
import struct
import sys
import time

s = socket.create_connection(("127.0.0.1", 1234), timeout=5)
s.settimeout(8)

def packet(payload: bytes) -> bytes:
    return b"$" + payload + b"#" + (b"%02x" % (sum(payload) & 0xFF))

def recv_reply(wait=8):
    out = b""
    end = time.time() + wait
    while time.time() < end:
        try:
            d = s.recv(65536)
            if not d:
                break
            out += d
            if len(d) < 65536:
                end = min(end, time.time() + 0.3)
        except socket.timeout:
            break
    if out:
        try:
            s.sendall(b"+")
        except OSError:
            pass
    return out

def cmd(payload, wait=8):
    s.sendall(packet(payload))
    return recv_reply(wait)

def readmem(addr, nwords):
    r = cmd(b"m%x,%x" % (addr, nwords * 4))
    for p in r.split(b"$"):
        q = p.split(b"#")[0]
        if not q or q.startswith(b"E"):
            continue
        if q.startswith(b"T05") or q.startswith(b"S05"):
            return None
        try:
            raw = bytes.fromhex(q.decode())
        except Exception:
            continue
        if len(raw) >= 4 * nwords:
            return struct.unpack("<%dI" % nwords, raw[:4 * nwords])
    return None

print("status: %r" % cmd(b"?", wait=4)[:60], flush=True)
for k in range(3):
    v = readmem(0x81d62258, 4)
    print("poll%d payload: %s" % (k, " ".join("%05x" % x for x in v) if v else "UNREADABLE"), flush=True)
    if k < 2:
        time.sleep(5)
q = readmem(0x801a8f0c, 8)
print("queue head: %s" % (" ".join("%08x" % x for x in q) if q else "UNREADABLE"), flush=True)
s.close()
print("done", flush=True)
