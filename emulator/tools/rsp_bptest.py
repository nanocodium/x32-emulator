#!/usr/bin/env python3
"""Breakpoint self-test: attach, read PC/LR, break on LR, expect a hit."""
import socket
import struct
import sys
import time

for _ in range(60):
    try:
        s = socket.create_connection(("127.0.0.1", 1234), timeout=2)
        break
    except OSError:
        time.sleep(0.5)
else:
    print("no connect")
    sys.exit(1)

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
    txt = g.split(b"$")[-1].split(b"#")[0]
    try:
        raw = bytes.fromhex(txt.decode())
        return struct.unpack("<16I", raw[:64])
    except Exception:
        return None


cmd(b"?")
r = getregs()
print(f"PC={r[15]:#010x} LR={r[14]:#010x} SP={r[13]:#010x}", flush=True)
bp = r[14] & 0xFFFFFFFE
print("bp-set:", cmd(f"Z0,{bp:x},4".encode())[:60], flush=True)
s.sendall(packet(b"c"))
deadline = time.time() + 15
hit = False
while time.time() < deadline:
    out = recv_reply(0.2)
    if out and (b"T05" in out or b"S05" in out):
        r2 = getregs()
        print(f"HIT PC={r2[15]:#010x}" if r2 else "HIT (noregs)", flush=True)
        hit = True
        break
print("RESULT:", "BP-WORKS" if hit else "BP-NO-HIT", flush=True)
cmd(f"z0,{bp:x},4".encode())
s.sendall(packet(b"D"))
time.sleep(0.3)
s.close()
