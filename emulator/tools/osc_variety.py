#!/usr/bin/env python3
"""Drive a variety of parameter changes: fader, mute, EQ, bus, FX, scene."""
import socket
import struct
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(0.6)


def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)


def msg(addr, *args):
    tags = ","
    body = b""
    for a in args:
        if isinstance(a, str):
            tags += "s"
            body += pad4(a.encode() + b"\x00")
        elif isinstance(a, float):
            tags += "f"
            body += struct.pack(">f", a)
        elif isinstance(a, int):
            tags += "i"
            body += struct.pack(">i", a)
    return pad4(addr.encode() + b"\x00") + pad4(tags.encode() + b"\x00") + body


def fire(addr, *args):
    s.sendto(msg(addr, *args), (host, port))
    print("-> %s %s" % (addr, args), flush=True)
    time.sleep(0.4)
    try:
        while True:
            data, _ = s.recvfrom(4096)
            print("   <- %r" % (data[:64],), flush=True)
    except socket.timeout:
        pass
    time.sleep(0.6)


fire("/ch/01/mix/fader", 0.1)
fire("/ch/01/mix/fader", 0.9)
fire("/ch/01/mix/on", 0)
fire("/ch/01/mix/on", 1)
fire("/ch/01/eq/1/g", 6.0)
fire("/ch/01/eq/1/g", -6.0)
fire("/bus/01/mix/fader", 0.5)
fire("/fx/1/par/01", 0.5)
fire("/save", "WATCH TEST")
fire("/load", "WATCH TEST")
fire("/ch/01/mix/fader", 0.75)
print("variety done", flush=True)
