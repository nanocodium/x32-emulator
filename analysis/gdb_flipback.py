#!/usr/bin/env python3
"""Liveness: flip CH1 source back to 1, poll payload for 99152 return."""
import socket
import struct
import time

def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)

o = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
o.bind(("0.0.0.0", 0))
body = pad4(b"/ch/01/config/source\x00") + pad4(b",i\x00") + struct.pack(">i", 1)
o.sendto(body, ("127.0.0.1", 10023))
print("flip src=1 sent", flush=True)

s = socket.create_connection(("127.0.0.1", 1234), timeout=5)
s.settimeout(8)

def packet(p: bytes) -> bytes:
    return b"$" + p + b"#" + (b"%02x" % (sum(p) & 0xFF))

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

def readmem(addr, nwords):
    s.sendall(packet(b"m%x,%x" % (addr, nwords * 4)))
    r = recv_reply()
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

for k in range(6):
    v = readmem(0x81d62258, 4)
    print("poll%d: %s" % (k, " ".join("%05x" % x for x in v) if v else "UNREADABLE"), flush=True)
    if v and v[0] == 0x99152:
        print("LIVE: payload restored to src1 state", flush=True)
        break
    time.sleep(4)
s.close()
print("done", flush=True)
