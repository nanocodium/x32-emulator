#!/usr/bin/env python3
"""Breakpoint self-test v2: break ON the idle PC itself, then make noise."""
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
pc = r[15] & 0xFFFFFFFE
print(f"PC={r[15]:#010x} CPSR?", flush=True)
print("bp-set:", cmd(f"Z0,{pc:x},4".encode())[:60], flush=True)
s.sendall(packet(b"c"))
deadline = time.time() + 15
hits = 0
while time.time() < deadline:
    out = recv_reply(0.2)
    if out and (b"T05" in out or b"S05" in out):
        hits += 1
        if hits <= 3:
            r2 = getregs()
            print(f"HIT#{hits} PC={r2[15]:#010x}" if r2 else "HIT", flush=True)
        s.sendall(packet(b"c"))
        if hits >= 5:
            break
print("RESULT:", "BP-WORKS" if hits else "BP-NO-HIT", f"hits={hits}", flush=True)
cmd(f"z0,{pc:x},4".encode())
s.sendall(packet(b"D"))
time.sleep(0.3)
s.close()
