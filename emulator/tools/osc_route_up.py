#!/usr/bin/env python3
"""Raise every master on the CH1->Main path; verify via /node reads.
Usage: osc_route_up.py host port
"""
import socket
import struct
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(1.5)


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
    time.sleep(0.25)


def node(sub):
    s.sendto(pad4(b"/node\x00") + pad4(b",s\x00") + pad4(sub.encode() + b"\x00"), (host, port))
    try:
        data, _ = s.recvfrom(16384)
        return data.split(b",s\x00")[-1].rstrip(b"\x00").decode('ascii', 'replace')
    except socket.timeout:
        return None


for addr, val in [("/ch/01/mix/fader", 0.75),
                  ("/main/st/mix/fader", 0.75),
                  ("/main/m/mix/fader", 0.75),
                  ("/bus/01/mix/fader", 0.75),
                  ("/bus/02/mix/fader", 0.75),
                  ("/mtx/01/mix/fader", 0.75)]:
    setp(addr, val)
time.sleep(2)
for sub in ("ch/01/mix", "main/st/mix", "main/m/mix", "bus/01/mix",
            "bus/02/mix", "mtx/01/mix"):
    print(node(sub), flush=True)
    time.sleep(0.15)
