#!/usr/bin/env python3
"""Minimal OSC client: set/get X32 channel name and fader, then report."""
import socket
import struct
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(4)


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


def query(addr, *args, wait=2):
    s.sendto(msg(addr, *args), (host, port))
    time.sleep(wait)
    try:
        data, _ = s.recvfrom(4096)
        return data
    except socket.timeout:
        return None


def decode(data):
    if not data or not data.startswith(b"/"):
        return repr(data)
    end = data.index(b"\x00")
    a = data[:end].decode()
    rest = data[(end + 4) & ~3:]
    tags_end = rest.index(b"\x00")
    tags = rest[:tags_end].decode()
    body = rest[(tags_end + 4) & ~3:]
    vals = []
    for t in tags[1:]:
        if t == "s":
            e = body.index(b"\x00")
            vals.append(body[:e].decode())
            body = body[(e + 4) & ~3:]
        elif t == "f":
            vals.append(struct.unpack(">f", body[:4])[0])
            body = body[4:]
        elif t == "i":
            vals.append(struct.unpack(">i", body[:4])[0])
            body = body[4:]
    return f"{a} {tags} {vals}"


print("name before :", decode(query("/ch/01/config/name")))
print("fader before:", decode(query("/ch/01/mix/fader")))

query("/ch/01/config/name", "EMU TEST")
query("/ch/01/mix/fader", 0.75)

print("name after  :", decode(query("/ch/01/config/name")))
print("fader after :", decode(query("/ch/01/mix/fader")))
s.close()
