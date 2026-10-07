#!/usr/bin/env python3
import socket
import struct
import sys
import time

ADDR = int(sys.argv[1], 16)
LEN = int(sys.argv[2])
TIMEOUT = float(sys.argv[3])
PORT = int(sys.argv[4]) if len(sys.argv) > 4 else 1234


def xfer(s, payload, wait):
    pkt = b"$" + payload + b"#" + bytes([sum(payload) & 0xFF])
    print(f">> {pkt!r}")
    s.sendall(pkt)
    time.sleep(wait)
    s.settimeout(2.0)
    out = b""
    end = time.time() + 6.0
    while time.time() < end:
        try:
            c = s.recv(4096)
            if not c:
                print("<< closed")
                return out
            out += c
        except socket.timeout:
            continue
    print(f"<< {out!r}")
    return out


s = socket.create_connection(("127.0.0.1", PORT), timeout=5)
print("connected")
time.sleep(1.0)
xfer(s, b"?", 1.5)
xfer(s, f"Z2,{ADDR:x},{LEN}".encode(), 1.0)
s.sendall(b"$c#63")
print(">> continue")
deadline = time.time() + TIMEOUT
while time.time() < deadline:
    s.settimeout(1.0)
    try:
        c = s.recv(4096)
    except socket.timeout:
        continue
    if not c:
        print("closed")
        break
    print("<<", c)
    if c.startswith(b"+"):
        continue
    xfer(s, b"g", 0.8)
    s.sendall(b"$c#63")
    print(">> continue")
s.close()
