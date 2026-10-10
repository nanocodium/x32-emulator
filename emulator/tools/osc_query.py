#!/usr/bin/env python3
"""Read a battery of routing/mute OSC nodes (no sets). Usage: osc_query.py host port"""
import socket
import struct
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023

NODES = [
    "/ch/01/mix/st", "/ch/01/mix/on", "/ch/01/mix/mono",
    "/ch/01/mix/fader", "/ch/01/mix/pan", "/ch/01/mix/mlevel",
    "/ch/01/config/source", "/ch/01/grp/dca", "/ch/01/grp/grp",
    "/ch/02/mix/st", "/ch/02/mix/on", "/ch/02/mix/fader",
    "/main/st/mix/on", "/main/st/mix/fader",
    "/bus/01/mix/on", "/bus/01/mix/fader",
    "/config/routing",
]

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(1.0)


def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)


for addr in NODES:
    pkt = pad4(addr.encode() + b"\x00") + pad4(b",\x00")
    try:
        s.sendto(pkt, (host, port))
        data, _ = s.recvfrom(4096)
        print("%-22s -> %s" % (addr, data.hex()))
    except socket.timeout:
        print("%-22s -> TIMEOUT" % addr)
    time.sleep(0.1)
