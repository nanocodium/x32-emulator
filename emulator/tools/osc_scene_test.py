#!/usr/bin/env python3
"""Persist a scene, reboot, then load it back and verify."""
import socket
import struct
import sys
import time

port = 10023


def client():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("0.0.0.0", 0))
    s.settimeout(0.5)
    return s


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


def ask(s, addr, *args, wait=0.5):
    s.sendto(msg(addr, *args), ("127.0.0.1", port))
    time.sleep(0.1)
    out = []
    end = time.time() + wait
    while time.time() < end:
        try:
            data, _ = s.recvfrom(8192)
            out.append(data)
        except socket.timeout:
            break
    return out


mode = sys.argv[1]
s = client()

if mode == "save":
    print("name  :", ask(s, "/ch/01/config/name"))
    print("fader :", ask(s, "/ch/01/mix/fader"))
    ask(s, "/ch/01/config/name", "PERSIST TEST")
    ask(s, "/ch/01/mix/fader", 0.6)
    print("save  :", ask(s, "/save", "SCAN TEST", wait=2.0))
    time.sleep(2)
elif mode == "load":
    print("name before:", ask(s, "/ch/01/config/name"))
    print("fader before:", ask(s, "/ch/01/mix/fader"))
    ask(s, "/ch/01/config/name", "OVERWRITTEN")
    ask(s, "/ch/01/mix/fader", 0.1)
    print("load  :", ask(s, "/load", "SCAN TEST", wait=2.0))
    time.sleep(1)
    print("name after :", ask(s, "/ch/01/config/name"))
    print("fader after:", ask(s, "/ch/01/mix/fader"))
s.close()
