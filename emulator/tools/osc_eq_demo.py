#!/usr/bin/env python3
"""Punch up the CH1 EQ via OSC (visibly changes the GUI graph)."""
import socket
import struct
import time

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(1)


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


def send(addr, *args):
    s.sendto(msg(addr, *args), ("127.0.0.1", 10023))
    time.sleep(0.05)


# make the EQ curve dramatic: boost lows, cut mids, boost highs
for i, g in enumerate((12.0, 9.0, -12.0, -9.0, 10.0, 12.0), start=1):
    send(f"/ch/01/eq/{i}/g", float(g))
    send(f"/ch/01/eq/{i}/q", 2.0)
    send(f"/ch/01/eq/{i}/on", 1)
send("/ch/01/eq/on", 1)
send("/ch/01/mix/fader", 0.8)
print("EQ updated")
s.close()
