#!/usr/bin/env python3
"""Sanity: BP at reset vector must hit immediately after continue from -S."""
import socket
import struct
import sys
import time

s = socket.create_connection(("127.0.0.1", 1234), timeout=5)
s.settimeout(8)


def packet(payload: bytes) -> bytes:
    return b"$" + payload + b"#" + (b"%02x" % (sum(payload) & 0xFF))


def recv_reply(wait=0.5):
    time.sleep(wait)
    out = b""
    end = time.time() + 6
    while time.time() < end:
        try:
            d = s.recv(8192)
            if not d:
                break
            out += d
            end = time.time() + 0.3
        except socket.timeout:
            break
    if out:
        s.sendall(b"+")
    return out


def cmd(payload, wait=0.5):
    s.sendall(packet(payload))
    return recv_reply(wait)


print("qSupported:", cmd(b"qSupported:multiprocess+")[:60], flush=True)
print("halt-reason:", cmd(b"?")[:60], flush=True)
print("Z0 resetvec:", cmd(b"Z0,80000000,4")[:40], flush=True)
s.sendall(packet(b"c"))
print("continued, waiting for stop...", flush=True)
out = recv_reply(0.5)
t0 = time.time()
while (b"T05" not in out and b"S05" not in out) and time.time() - t0 < 10:
    time.sleep(0.5)
    out += recv_reply(0.5)
print("stop:", out[:80], flush=True)
g = cmd(b"g")
for p in g.split(b"$"):
    q = p.split(b"#")[0]
    try:
        raw = bytes.fromhex(q.decode())
    except Exception:
        continue
    if len(raw) >= 64:
        r = struct.unpack("<16I", raw[:64])
        print("pc=%08x r0=%08x" % (r[15], r[0]), flush=True)
        break
cmd(b"z0,80000000,4")
cmd(b"D")
s.close()
print("done", flush=True)
