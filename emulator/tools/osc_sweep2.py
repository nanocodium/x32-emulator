#!/usr/bin/env python3
"""Second sweep: bus masters, DCA, matrix, send levels, mono (MARKed).
Usage: osc_sweep2.py host port
"""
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


# bus masters 1-4 up (0.75), then back down
for b in (1, 2, 3, 4):
    setp("/bus/%02d/mix/fader" % b, 0.75)
    time.sleep(1)
# DCA 1 fader down/up (ch1 not in DCA, control test)
setp("/dca/1/fader", 0.0)
time.sleep(1)
setp("/dca/1/fader", 0.75)
time.sleep(1)
# matrix 1 master up
setp("/mtx/01/mix/fader", 0.75)
time.sleep(1)
# ch1 sends to bus 1/2/3 levels
for b in (1, 2, 3):
    setp("/ch/01/mix/%02d" % b, 0.75)
    time.sleep(1)
# main mono master up
setp("/main/m/mix/fader", 0.75)
time.sleep(1)
# bus masters back down
for b in (1, 2, 3, 4):
    setp("/bus/%02d/mix/fader" % b, 0.0)
    time.sleep(1)
print("MARK %.1f done" % (time.time()-t0), flush=True)
