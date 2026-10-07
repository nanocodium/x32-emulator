#!/usr/bin/env python3
"""Watchpoint probe: rsp_watch.py <addr_hex> <len> <seconds>
Reads addr first, sets a write-watch, reports hitting PCs with regs."""
import socket
import struct
import sys
import time

addr = int(sys.argv[1], 16)
ln = int(sys.argv[2]) if len(sys.argv) > 2 else 1
window = int(sys.argv[3]) if len(sys.argv) > 3 else 60

for _ in range(120):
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


def read_mem(a, length):
    out = cmd(f"m{a:x},{length:x}".encode())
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


cmd(b"?")
raw = read_mem(addr, 16)
print(f"mem {addr:#x}: {raw.hex() if raw else 'READFAIL'}", flush=True)
print("watch-set:", cmd(f"Z2,{addr:x},{ln}".encode())[:60], flush=True)
s.sendall(packet(b"c"))

deadline = time.time() + window
hits = 0
while time.time() < deadline:
    out = recv_reply(0.2)
    if not out or (b"T05" not in out and b"S05" not in out):
        continue
    hits += 1
    r = getregs()
    if r:
        print(f"[{hits}] PC={r[15]:#010x} r0={r[0]:#010x} r1={r[1]:#010x} "
              f"r2={r[2]:#010x} r3={r[3]:#010x} lr={r[14]:#010x}", flush=True)
    s.sendall(packet(b"c"))

cmd(f"z2,{addr:x},{ln}".encode())
s.sendall(packet(b"D"))
time.sleep(0.3)
s.close()
print("done, hits:", hits)
