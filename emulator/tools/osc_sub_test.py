#!/usr/bin/env python3
"""Test X32 OSC subscription push paths (/xremote, /subscribe)."""
import socket
import struct
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(0.5)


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
    print(f"-> {addr} {args}")
    s.sendto(msg(addr, *args), (host, port))


def drain(seconds, tag):
    end = time.time() + seconds
    while time.time() < end:
        try:
            data, _ = s.recvfrom(8192)
        except socket.timeout:
            continue
        e = data.find(b"\x00")
        print(f"  <- [{tag}] {data[:80]!r}")


send("/xremote")
time.sleep(1)
drain(2, "after /xremote")

send("/subscribe", "/ch/02/mix/fader", 1)
time.sleep(1)
drain(2, "after /subscribe")

send("/ch/02/mix/fader", 0.25)
time.sleep(1)
drain(3, "after param change")

send("/renew")
time.sleep(0.5)
drain(1, "after /renew")

s.close()
