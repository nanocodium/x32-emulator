#!/usr/bin/env python3
"""Count hits of the per-block key advance call (0x80132884)."""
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

s.settimeout(2)


def packet(payload: bytes) -> bytes:
    return b"$" + payload + b"#" + (b"%02x" % (sum(payload) & 0xFF))


def drain():
    out = b""
    end = time.time() + 1.0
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


time.sleep(0.5)
s.sendall(packet(b"?"))
time.sleep(0.5)
drain()
s.sendall(packet(b"Z0,80132884,4"))
time.sleep(0.5)
print("bp:", drain())
s.sendall(packet(b"c"))

count = 0
deadline = time.time() + 50
while time.time() < deadline:
    try:
        d = s.recv(8192)
    except socket.timeout:
        continue
    if not d:
        break
    if b"T05" not in d and b"S05" not in d:
        continue
    count += 1
    s.sendall(b"+")
    s.sendall(packet(b"c"))
    if count >= 6000:
        break

print("advance calls counted:", count)
s.sendall(packet(b"D"))
time.sleep(0.3)
s.close()
