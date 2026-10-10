#!/usr/bin/env python3
"""Third sweep: source select, mute-group/DCA/bus-on toggles, send levels.
Usage: osc_sweep3.py host port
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
    return pad4(addr.encode() + b"\x00") + pad4(tags.encode() + b"\x00") + body


def setp(addr, *args):
    s.sendto(msg(addr, *args), (host, port))
    time.sleep(0.3)
    s.sendto(msg(addr), (host, port))
    try:
        data, _ = s.recvfrom(4096)
        val = data.hex()[-12:]
    except socket.timeout:
        val = None
    print("MARK %.1f set %s %s -> %r" % (time.time()-t0, addr, args, val),
          flush=True)


# channel source cycling (input routing!)
for src in (0, 2, 1):
    setp("/ch/01/config/source", src)
    time.sleep(2)
# mute group 1 master toggle
setp("/config/mute/1", 1)
time.sleep(2)
setp("/config/mute/1", 0)
time.sleep(2)
# DCA 1 on toggle
setp("/dca/1/on", 0)
time.sleep(2)
setp("/dca/1/on", 1)
time.sleep(2)
# bus 1 on toggle
setp("/bus/01/mix/on", 0)
time.sleep(2)
setp("/bus/01/mix/on", 1)
time.sleep(2)
# main mono on toggle
setp("/main/m/mix/on", 0)
time.sleep(2)
setp("/main/m/mix/on", 1)
time.sleep(2)
# send on/off toggles (levels unknown; on/off known int)
setp("/ch/01/mix/01", 0)
time.sleep(2)
setp("/ch/01/mix/01", 1)
time.sleep(2)
print("MARK %.1f done" % (time.time()-t0), flush=True)
