#!/usr/bin/env python3
"""Drive CH1 fader through the normal OSC control path with timestamps.

X32 fader law (piecewise): f>=0.5: dB = 40f-30; 0.25<=f<0.5: dB = 80f-50.
0.75 -> 0 dB, 0.375 -> -20 dB.
"""
import socket
import struct
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023
hold = float(sys.argv[3]) if len(sys.argv) > 3 else 4.0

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
    time.sleep(0.2)
    s.sendto(msg(addr), (host, port))
    try:
        data, _ = s.recvfrom(1024)
        val = struct.unpack(">f", data[-4:])[0] if data[-8:-4] else None
    except socket.timeout:
        val = None
    print("%.3f set %s %s -> readback %r" % (time.time(), addr, args, val),
          flush=True)


setp("/ch/01/mix/on", 1)
setp("/main/st/mix/fader", 0.75)
setp("/ch/01/mix/fader", 0.75)
time.sleep(hold)
print("%.3f MARK fader -> 0.375 (-20 dB)" % time.time(), flush=True)
setp("/ch/01/mix/fader", 0.375)
time.sleep(hold)
print("%.3f MARK done" % time.time(), flush=True)
