#!/usr/bin/env python3
"""Brute-force probe routing/output/scene OSC nodes (read-only GETs).
Usage: osc_brute.py host port. Prints only nodes that REPLY."""
import socket
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(0.4)


def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)


CANDS = []
for pre in ("out", "outputs", "routing", "aes50", "aes50a", "aes50b",
            "card", "p16", "xlr", "auxout", "mon", "monitor", "talkback",
            "main", "bus", "mtx", "dca", "grp", "auxin", "usb", "show",
            "scene", "snippet", "preset", "library", "setup", "config",
            "rout", "patch", "io", "xinfo"):
    CANDS.append("/" + pre)
for pre in ("config/routing", "routing", "outputs", "out"):
    for suf in ("in01", "in1", "out01", "out1", "aes50a", "aes50b", "card",
                "aux", "xlr", "main", "01", "1", "src", "source", "patch",
                "assign", "on"):
        CANDS.append("/" + pre + "/" + suf)
for n in ("st", "on", "mono", "source", "src", "patch"):
    CANDS.append("/main/st/mix/" + n)
    CANDS.append("/main/m/mix/" + n)
    CANDS.append("/bus/01/mix/" + n)
    CANDS.append("/mtx/01/mix/" + n)
    CANDS.append("/dca/1/" + n)
    CANDS.append("/ch/01/config/" + n)
    CANDS.append("/ch/01/mix/" + n)
    CANDS.append("/ch/01/grp/" + n)

print('probing %d candidates...' % len(CANDS), flush=True)
hits = 0
for addr in CANDS:
    pkt = pad4(addr.encode() + b"\x00") + pad4(b",\x00")
    try:
        s.sendto(pkt, (host, port))
        data, _ = s.recvfrom(4096)
        print("HIT %-28s -> %s" % (addr, data.hex()[:96]), flush=True)
        hits += 1
    except socket.timeout:
        pass
print('done, %d hits' % hits, flush=True)
