#!/usr/bin/env python3
"""Smoke-test the TCP bridge from WSL: query live params, print raw values.
Usage: python3 bridge_smoke.py [tcp_port]
"""
import socket
import struct
import sys
import time

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 10024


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


def recvall(c, n):
    buf = b""
    while len(buf) < n:
        d = c.recv(n - len(buf))
        if not d:
            return None
        buf += d
    return buf


def ask(payload, timeout=4.0):
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.settimeout(timeout + 2)
    try:
        s.connect(("127.0.0.1", PORT))
        s.sendall(struct.pack(">I", len(payload)) + payload)
        hdr = recvall(s, 4)
        if hdr is None:
            return None
        (n,) = struct.unpack(">I", hdr)
        if n == 0xFFFFFFFF:
            return b""
        return recvall(s, n)
    except OSError as e:
        return "ERR:%s" % e
    finally:
        s.close()


def decode(data):
    if not data:
        return "(no reply)"
    if isinstance(data, str):
        return data
    if not data.startswith(b"/"):
        return repr(data[:80])
    try:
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
                vals.append(round(struct.unpack(">f", body[:4])[0], 4))
                body = body[4:]
            elif t == "i":
                vals.append(struct.unpack(">i", body[:4])[0])
                body = body[4:]
            else:
                vals.append("?%s" % t)
                break
        return "%s %s" % (a, vals)
    except Exception as e:
        return "raw=%r (%s)" % (data[:60], e)


addrs = ["/xinfo", "/ch/01/mix/fader", "/ch/01/mix/on", "/ch/01/mix/pan",
         "/ch/01/mix/st", "/ch/01/ha/gain", "/ch/01/config/source",
         "/ch/01/config/name", "/main/st/mix/fader", "/main/st/mix/on"]
for a in addrs:
    print("%-22s <- %s" % (a, decode(ask(msg(a)))), flush=True)
    time.sleep(0.2)
