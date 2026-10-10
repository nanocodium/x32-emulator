#!/usr/bin/env python3
"""Fourth sweep: bus/matrix ST (to-Main) assigns. Usage: osc_sweep4.py host port."""
import socket
import struct
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023
t0 = time.time()

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(1.0)


def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)


def msg(addr, *args):
    tags = ","
    body = b""
    for a in args:
        if isinstance(a, float):
            tags += "f"
            body += struct.pack(">f", a)
        elif isinstance(a, int):
            tags += "i"
            body += struct.pack(">i", a)
    return pad4(addr.encode() + b"\x00") + pad4(tags.encode() + b"\x00") + body


def setp(addr, *args):
    s.sendto(msg(addr, *args), (host, port))
    time.sleep(0.3)
    s.sendto(msg(addr), (host, port))
    try:
        data, _ = s.recvfrom(4096)
        val = data.hex()[-12:]
    except socket.timeout:
        val = None
    print("MARK %.1f set %s %s -> %r" % (time.time()-t0, addr, args, val),
          flush=True)


for b in (1, 2, 3, 4):
    setp("/bus/%02d/mix/st" % b, 1)
    time.sleep(2)
for b in (1, 2):
    setp("/mtx/%02d/mix/st" % b, 1)
    time.sleep(2)
print("MARK %.1f done" % (time.time()-t0), flush=True)
