#!/usr/bin/env python3
"""Route CH1 to Main LR on the emulated X32 over OSC, with readbacks.

X32 nodes used (all standard, implemented by the real firmware):
  /ch/01/mix/st   int  Main LR assign (ST)
  /ch/01/mix/on   int  channel mute (1 = on/unmuted)
  /ch/01/mix/mono int  centre/mono (leave 0)
  /main/st/mix/on int  Main master mute (1 = on)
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


def setp(addr, *args):
    s.sendto(msg(addr, *args), (host, port))
    time.sleep(0.2)
    s.sendto(msg(addr), (host, port))
    try:
        data, _ = s.recvfrom(1024)
        val = data.hex()[-16:]
    except socket.timeout:
        val = None
    print("%.3f set %s %s -> readback %r" % (time.time(), addr, args, val),
          flush=True)


setp("/ch/01/mix/st", 1)
setp("/ch/01/mix/on", 1)
setp("/ch/01/mix/mono", 0)
setp("/main/st/mix/on", 1)
