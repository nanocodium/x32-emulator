#!/usr/bin/env python3
"""Try SET on -show nodes (recall scene/cue 0 = safe no-op if empty).
Usage: osc_showset.py host port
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
        elif isinstance(a, bytes):
            tags += "s"
            body += pad4(a + b"\x00")
    return pad4(addr.encode() + b"\x00") + pad4(tags.encode() + b"\x00") + body


for addr, args in [("-show/showfile/scene", (0,)),
                   ("-show/showfile/cue", (0,)),
                   ("-show/showfile/show", (0,))]:
    s.sendto(msg(addr, *args), (host, port))
    time.sleep(0.4)
    s.sendto(msg(addr), (host, port))
    try:
        data, _ = s.recvfrom(4096)
        print("SET %s %s -> reply %s" % (addr, args, data.hex()[:120]), flush=True)
    except socket.timeout:
        print("SET %s %s -> TIMEOUT (no reply)" % (addr, args), flush=True)
    time.sleep(0.3)
