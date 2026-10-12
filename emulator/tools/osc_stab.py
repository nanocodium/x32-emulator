#!/usr/bin/env python3
"""ST off/on A/B with fader steps, via '/' scene-lines + /node verify.
Usage: osc_stab.py host port [hold]
States: ST0+fader0dB -> ST1+fader0dB -> ST1+fader-20dB.
"""
import socket
import struct
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023
hold = float(sys.argv[3]) if len(sys.argv) > 3 else 6.0
t0 = time.time()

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
    time.sleep(0.25)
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


def scene(line):
    send("/", line)
    time.sleep(0.4)


# baseline: ch1 on, master up
send("/ch/01/mix/on", 1)
send("/main/st/mix/on", 1)
send("/main/st/mix/fader", 0.75)
# Config A: ST OFF, fader 0dB (scene-line form)
scene("ch/01/mix ON 0.0 OFF +0 OFF -oo")
print("MARK %.1f A: %s" % (time.time()-t0, node("ch/01/mix")), flush=True)
time.sleep(hold)
# Config B: ST ON, fader 0dB
scene("ch/01/mix ON 0.0 ON +0 OFF -oo")
print("MARK %.1f B: %s" % (time.time()-t0, node("ch/01/mix")), flush=True)
time.sleep(hold)
# fader to -20dB (ST still on)
send("/ch/01/mix/fader", 0.375)
print("MARK %.1f FADER: %s" % (time.time()-t0, node("ch/01/mix")), flush=True)
time.sleep(hold)
print("MARK %.1f done" % (time.time()-t0), flush=True)
