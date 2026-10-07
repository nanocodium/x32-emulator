#!/usr/bin/env python3
"""Scan X32 OSC parameter coverage against the emulated console."""
import socket
import struct
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(0.4)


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


def query(addr, *args):
    s.sendto(msg(addr, *args), (host, port))
    time.sleep(0.05)
    out = []
    end = time.time() + 0.35
    while time.time() < end:
        try:
            data, _ = s.recvfrom(8192)
            out.append(data)
        except socket.timeout:
            break
    return out


addrs = [
    "/ch/01/mix/fader", "/ch/01/mix/on", "/ch/01/config/name",
    "/ch/01/config/color", "/ch/01/eq/1/g", "/ch/01/gate/threshold",
    "/bus/1/mix/fader", "/bus/1/config/name",
    "/aux/1/mix/fader", "/fx/1/type", "/fx/1/par/01",
    "/main/st/mix/fader", "/dca/1/config/name", "/mtx/1/mix/fader",
    "/config/mute", "/config/solo",
    "/scene/01/name", "/scene/01/load", "/showfile/name",
]
for a in addrs:
    rep = query(a)
    if rep:
        for r in rep[:1]:
            print(f"{a:28s} <- {r[:72]!r}")
    else:
        print(f"{a:28s} <- (no reply)")

for cmd, args in (("/save", ("SCAN TEST",)), ("/load", ("SCAN TEST",)),
                  ("/save", ()), ("/load", ())):
    rep = query(cmd, *args)
    print(f"{cmd} {args} <- {[(r[:60]) for r in rep[:2]] if rep else '(no reply)'}")

s.close()
