#!/usr/bin/env python3
"""Test '/' scene-write mechanism: send scene-formatted lines via root node.
Usage: osc_scenewrite.py host port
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
    time.sleep(0.3)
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


print("baseline:", node("ch/01/mix"), flush=True)
# 1. scene-format write via root '/': full mix line, fader -10dB
r = send("/", "ch/01/mix ON -10.0 ON +0 OFF -oo")
print("scene-write reply:", (r.hex()[:80] if r else None), flush=True)
time.sleep(0.5)
print("after scene-write:", node("ch/01/mix"), flush=True)
print("leaf fader:", send("/ch/01/mix/fader"), flush=True)
# 2. restore via scene-write to 0dB Seth style (+0.0 dB)
r = send("/", "ch/01/mix ON +0.0 ON +0 OFF -oo")
print("restore reply:", (r.hex()[:80] if r else None), flush=True)
time.sleep(0.5)
print("after restore:", node("ch/01/mix"), flush=True)
# 3. variant: leading slash in payload
r = send("/", "/ch/01/mix/st ON")
print("slash-payload reply:", (r.hex()[:80] if r else None), flush=True)
time.sleep(0.3)
print("st now:", send("/ch/01/mix/st"), flush=True)
