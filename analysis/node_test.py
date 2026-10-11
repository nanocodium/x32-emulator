#!/usr/bin/env python3
"""Test aggregate /node GETs on live firmware. Usage: node_test.py host port."""
import socket
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(1.5)


def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)


def get_string_node(node, arg):
    pkt = pad4(b"/node\x00") + pad4(b",s\x00") + pad4(arg.encode() + b"\x00")
    s.sendto(pkt, (host, port))
    try:
        data, _ = s.recvfrom(8192)
        return data
    except socket.timeout:
        return None


for sub in ("ch/01/mix", "ch/01/config", "outputs/main", "config/routing/OUT",
            "main/st/mix", "bus/01/mix"):
    d = get_string_node("/node", sub)
    if d is None:
        print("/node %s -> TIMEOUT" % sub, flush=True)
    else:
        print("/node %s -> %d bytes: %r" % (sub, len(d), d[:200]), flush=True)
    time.sleep(0.2)
