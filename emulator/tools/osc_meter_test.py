#!/usr/bin/env python3
"""Exercise OSC meter subscriptions and /xremote against the emulated X32."""
import socket
import struct
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(2)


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


def send(addr, *args):
    s.sendto(msg(addr, *args), (host, port))


# 1) /xremote subscription (X32-Edit style)
send("/xremote")
time.sleep(0.5)

# 2) meter subscription forms
send("/meters", "meters/1")
send("/meters/1", 1)
send("/meters", 1)
time.sleep(0.5)

# collect everything for 4 seconds
seen = {}
end = time.time() + 4
while time.time() < end:
    try:
        data, _ = s.recvfrom(8192)
    except socket.timeout:
        continue
    addr_end = data.find(b"\x00")
    addr = data[:addr_end].decode(errors="replace")
    seen[addr] = seen.get(addr, 0) + 1
    if seen[addr] == 1:
        print(f"<- {addr} (len {len(data)}): {data[:64]!r}")

print("message counts:", seen)
s.close()
