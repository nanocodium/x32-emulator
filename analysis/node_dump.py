#!/usr/bin/env python3
"""Dump full routing-relevant subtrees via /node. Usage: node_dump.py host port."""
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


def node(sub):
    pkt = pad4(b"/node\x00") + pad4(b",s\x00") + pad4(sub.encode() + b"\x00")
    s.sendto(pkt, (host, port))
    try:
        data, _ = s.recvfrom(16384)
        # reply: 'node' + ',s' + text lines
        txt = data.split(b",s\x00")[-1].rstrip(b"\x00").decode('ascii', 'replace')
        return txt
    except socket.timeout:
        return None


SUBS = ["ch/01/config", "ch/01/mix"] + ["ch/01/mix/%02d" % b for b in (1, 2)] + \
       ["ch/01/grp", "main/st/mix", "main/st/config", "main/m/mix",
        "bus/01/mix", "bus/02/mix", "mtx/01/mix", "dca/1",
        "outputs/main", "config/routing/OUT", "config/routing/IN",
        "config/mute", "headamp/000"]
for sub in SUBS:
    t = node(sub)
    print(("= %-22s %s" % (sub, t if t else "TIMEOUT"))[:130], flush=True)
    time.sleep(0.15)
