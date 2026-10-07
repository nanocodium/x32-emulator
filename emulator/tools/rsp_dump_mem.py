#!/usr/bin/env python3
"""Dump a physical memory range over the gdbstub m packet.

Usage: rsp_dump_mem.py <addr_hex> <len_hex> <outfile>
"""
import socket
import sys
import time

addr = int(sys.argv[1], 16)
length = int(sys.argv[2], 16)
out = sys.argv[3]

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


def recv_until(timeout=10.0, want=None):
    out = b""
    end = time.time() + timeout
    while time.time() < end:
        try:
            d = s.recv(65536)
            if not d:
                break
            out += d
            if want and want in out:
                break
            end = time.time() + 1.0
        except socket.timeout:
            break
    return out


time.sleep(0.5)
s.sendall(packet(b"?"))
time.sleep(0.5)
recv_until(3.0)

data = bytearray()
off = 0
chunk = 0x4000
while off < length:
    n = min(chunk, length - off)
    s.sendall(packet(f"m{addr + off:x},{n:x}".encode()))
    rep = recv_until(15.0, want=b"#")
    if b"+" == rep[:1]:
        rep = rep[1:]
    if not rep.startswith(b"$"):
        print(f"bad reply at {off:#x}: {rep[:40]!r}")
        break
    txt = rep[1:].split(b"#")[0]
    try:
        data += bytes.fromhex(txt.decode())
    except Exception as e:
        print("hex decode fail", e, rep[:60])
        break
    s.sendall(b"+")
    off += n
    if off % 0x10000 == 0:
        print(f"  {off:#x} bytes")

open(out, "wb").write(data)
print(f"wrote {len(data)} bytes to {out}")
s.sendall(packet(b"D"))
time.sleep(0.3)
s.close()
