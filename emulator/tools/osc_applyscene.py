#!/usr/bin/env python3
"""Apply a scene file's data lines via '/' bulk writes + /node verify.
Usage: osc_applyscene.py host port scenefile [verify-node]
Sends each non-comment line as '/ ,s "<line>"', then reads back verify-node.
"""
import socket
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023
scenefile = sys.argv[3] if len(sys.argv) > 3 else "/mnt/d/x32/analysis/minimal_routed.scn"
verify = sys.argv[4] if len(sys.argv) > 4 else "ch/01/mix"

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(1.5)


def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)


def send(addr, *args):
    tags = ","
    body = b""
    for a in args:
        if isinstance(a, float):
            tags += "f"
            body += struct.pack(">f", a)
        elif isinstance(a, int):
            tags += "i"
            body += struct.pack(">i", a)
        elif isinstance(a, str):
            tags += "s"
            body += pad4(a.encode() + b"\x00")
    pkt = pad4(addr.encode() + b"\x00") + pad4(tags.encode() + b"\x00") + body
    s.sendto(pkt, (host, port))
    time.sleep(0.05)
    try:
        data, _ = s.recvfrom(16384)
        return data
    except socket.timeout:
        return None


def node(sub):
    d = send("/node", sub)
    if d is None:
        return None
    return d.split(b",s\x00")[-1].rstrip(b"\x00").decode('ascii', 'replace')


n = 0
for ln in open(scenefile):
    ln = ln.strip()
    if not ln or ln.startswith("#"):
        continue
    r = send("/", ln)
    n += 1
    if r is None:
        print("NOREPLY: %s" % ln, flush=True)
print("sent %d scene lines" % n, flush=True)
time.sleep(1.0)
print("verify [%s]: %s" % (verify, node(verify)), flush=True)
