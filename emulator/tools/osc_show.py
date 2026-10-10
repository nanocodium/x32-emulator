#!/usr/bin/env python3
"""Read-only probe of -show/showfile OSC nodes. Usage: osc_show.py host port."""
import socket
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(1.0)


def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)


NODES = [
    "-show/showfile/scene", "-show/showfile/cue", "-show/showfile/show",
    "-show/showfile/snippet", "-show/preamp", "-show/show",
    "-show/cue", "-show/scene", "-prefs/show",
    "/Show_Scenes_Snippets",
]
for addr in NODES:
    pkt = pad4(addr.encode() + b"\x00") + pad4(b",\x00")
    try:
        s.sendto(pkt, (host, port))
        data, _ = s.recvfrom(4096)
        print("HIT %-26s -> %s" % (addr, data.hex()[:160]), flush=True)
    except socket.timeout:
        print("--- %-26s TIMEOUT" % addr, flush=True)
    time.sleep(0.15)
