#!/usr/bin/env python3
"""Sixth sweep: send TYPE/PAN/LEVEL, routing strings, output sources.
String args per X32SetScene (Xp_list values); ints/floats as before.
Usage: osc_sweep6.py host port
"""
import socket
import struct
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023
t0 = time.time()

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
        elif isinstance(a, str):
            tags += "s"
            body += pad4(a.encode() + b"\x00")
    return pad4(addr.encode() + b"\x00") + pad4(tags.encode() + b"\x00") + body


def setp(addr, *args):
    s.sendto(msg(addr, *args), (host, port))
    time.sleep(0.3)
    s.sendto(msg(addr), (host, port))
    try:
        data, _ = s.recvfrom(4096)
        val = data.hex()[-24:]
    except socket.timeout:
        val = None
    print("MARK %.1f set %s %s -> %r" % (time.time()-t0, addr, args, val),
          flush=True)


# input routing reaffirm (strings, as X32SetScene sends them)
setp("/config/routing/IN/1-8", "AN1-8")
setp("/config/routing/IN/9-16", "AN9-16")
# output bank routing (XLR out banks; FPGA-side but harmless)
setp("/config/routing/OUT/1-4", "OUT1-4")
setp("/config/routing/OUT/5-8", "OUT5-8")
# XLR output source patch: try Main L/R IDs on outs 15/16 (ints)
setp("/outputs/main/15/src", 1)
setp("/outputs/main/15/pos", "POST")
setp("/outputs/main/16/src", 2)
setp("/outputs/main/16/pos", "POST")
# ch1 sends 1-4: ON + LEVEL + PAN center + TYPE POST (fader-following)
for b in (1, 2, 3, 4):
    setp("/ch/01/mix/%02d/on" % b, 1)
    setp("/ch/01/mix/%02d/level" % b, 0.75)
    setp("/ch/01/mix/%02d/pan" % b, 0)
    setp("/ch/01/mix/%02d/type" % b, "POST")
    time.sleep(1)
# ch1 main path reaffirm + fader steps for the fader test
setp("/ch/01/mix/on", 1)
setp("/ch/01/mix/fader", 0.75)
setp("/ch/01/mix/st", 1)
setp("/main/st/mix/on", 1)
setp("/main/st/mix/fader", 0.75)
time.sleep(4)
print("MARK %.1f FADER -> 0.375" % (time.time()-t0), flush=True)
setp("/ch/01/mix/fader", 0.375)
time.sleep(4)
print("MARK %.1f done" % (time.time()-t0), flush=True)
