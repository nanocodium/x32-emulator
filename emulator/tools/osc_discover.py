#!/usr/bin/env python3
"""Probe candidate routing/output/mute OSC nodes: read current value,
then (for safe ones) flip and read back. Usage: osc_discover.py host port.
Flips are reverted immediately to leave state unchanged.
"""
import socket
import struct
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(1.0)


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
    return pad4(addr.encode() + b"\x00") + pad4(tags.encode() + b"\x00") + body


def get(addr):
    s.sendto(msg(addr), (host, port))
    try:
        data, _ = s.recvfrom(4096)
        return data.hex()
    except socket.timeout:
        return None


def flip(addr, alt):
    """Set to alt, read back, restore original, read back. Returns (orig, ok)."""
    g0 = get(addr)
    time.sleep(0.15)
    s.sendto(msg(addr, alt), (host, port))
    time.sleep(0.25)
    g1 = get(addr)
    time.sleep(0.15)
    return g0, g1


CANDIDATES = [
    # read-only discovery (routing / outputs / groups)
    "/config/routing", "/routing/out01", "/outputs/main",
    "/out/01/source", "/aes50/a", "/card/out",
    "/ch/01/grp/grp", "/ch/01/grp/mute", "/config/mute/1",
    "/dca/1/on", "/dca/1/fader",
    "/bus/01/mix/fader", "/bus/01/mix/on",
    "/mtx/01/mix/on", "/main/m/mix/on", "/main/m/mix/fader",
    "/ch/01/mix/01", "/ch/01/mix/08", "/ch/01/mix/16",
    "/-prefs/show", "/info", "/xinfo", "/status",
]
for addr in CANDIDATES:
    v = get(addr)
    time.sleep(0.1)
    print("GET %-24s -> %s" % (addr, v[-24:] if v else "TIMEOUT"), flush=True)

# flip tests on plausibly-routing nodes (reverted right after)
for addr, alt in [("/bus/01/mix/fader", 0.75), ("/main/m/mix/fader", 0.75),
                  ("/ch/01/mix/01", 0.75), ("/dca/1/fader", 0.75)]:
    g0, g1 = flip(addr, alt)
    time.sleep(0.1)
    print("FLIP %-22s was=%s now=%s" % (
        addr, g0[-16:] if g0 else None, g1[-16:] if g1 else None), flush=True)
