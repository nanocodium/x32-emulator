#!/usr/bin/env python3
import socket
import struct
import sys
import time

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(0.4)


def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)


def msg(addr):
    return pad4(addr.encode() + b"\x00") + pad4(b",\x00\x00\x00")


for a in ("/bus/01/mix/fader", "/bus/1/mix/fader", "/bus/01/config/name",
          "/aux/01/mix/fader", "/aux/1/mix/fader", "/mtx/01/mix/fader",
          "/mtx/1/mix/fader", "/main/m/mix/fader", "/main/st/config/name",
          "/ch/01/gate/thr", "/ch/01/dyn/thr", "/ch/01/preamp/trim",
          "/ch/01/eq/1/f", "/fx/1/par/02", "/fx/1/par/16"):
    s.sendto(msg(a), ("127.0.0.1", 10023))
    time.sleep(0.05)
    try:
        data, _ = s.recvfrom(4096)
        print(f"{a:26s} <- {data[:60]!r}")
    except socket.timeout:
        print(f"{a:26s} <- (no reply)")
s.close()
