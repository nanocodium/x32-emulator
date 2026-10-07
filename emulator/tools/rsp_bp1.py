#!/usr/bin/env python3
"""Single-breakpoint probe: rsp_bp1.py <bp_hex> [max_hits]

Logs PC/regs at each hit; if r2 or r0 looks like a RAM string pointer, dumps it.
Continues automatically; stops after max_hits (default 10).
"""
import socket
import struct
import sys
import time

bp = int(sys.argv[1], 16)
max_hits = int(sys.argv[2]) if len(sys.argv) > 2 else 10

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


def read_mem(addr, length):
    out = cmd(f"m{addr:x},{length:x}".encode())
    txt = out.split(b"$")[-1].split(b"#")[0]
    try:
        return bytes.fromhex(txt.decode())
    except Exception:
        return b""


def getregs():
    g = cmd(b"g")
    txt = g.split(b"$")[-1].split(b"#")[0]
    try:
        raw = bytes.fromhex(txt.decode())
        return struct.unpack("<16I", raw[:64])
    except Exception:
        return None


time.sleep(0.5)
print("stop:", cmd(b"?"))
print(f"bp {bp:#x}:", cmd(f"Z0,{bp:x},4".encode()))
s.sendall(packet(b"c"))
print(">> continue")

deadline = time.time() + 50
hits = 0
while time.time() < deadline and hits < max_hits:
    out = recv_reply(0.2)
    if not out or (b"T05" not in out and b"S05" not in out):
        continue
    hits += 1
    r = getregs()
    if not r:
        continue
    print(f"[{hits}] PC={r[15]:#010x} r0={r[0]:#010x} r1={r[1]:#010x} r2={r[2]:#010x} r3={r[3]:#010x} lr={r[14]:#010x}")
    for reg, name in ((r[2], "r2"), (r[0], "r0"), (r[1], "r1")):
        if 0x80000000 <= reg < 0x80400000:
            raw = read_mem(reg, 64)
            if raw and all(32 <= b < 127 or b == 0 for b in raw[:32]):
                z = raw.find(b"\x00")
                print(f"      {name} str: {raw[:z if z >= 0 else len(raw)]!r}")
                break
    if r[15] == bp:
        s.sendall(packet(b"c"))
    else:
        break

s.sendall(packet(b"D"))
time.sleep(0.3)
s.close()
print("done, hits:", hits)
