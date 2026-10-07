#!/usr/bin/env python3
import socket
import struct
import sys
import time

ADDR = int(sys.argv[1], 16)
LEN = int(sys.argv[2])
TIMEOUT = float(sys.argv[3])

for _ in range(60):
    try:
        s = socket.create_connection(("127.0.0.1", 1234), timeout=2)
        break
    except OSError:
        time.sleep(0.5)
else:
    print("no connect")
    sys.exit(1)

s.settimeout(8)


def cmd(payload, wait):
    s.sendall(b"$" + payload + b"#" + bytes([sum(payload) & 0xFF]))
    time.sleep(wait)
    try:
        d = s.recv(4096)
    except Exception as e:
        d = b""
        print(f"recv err: {e}")
    print(f">> {payload!r}  << {d!r}")
    return d


time.sleep(1)
cmd(b"?", 2.0)

cmd(f"Z2,{ADDR:x},{LEN}".encode(), 2.0)

s.sendall(b"$c#63")
print(">> continue")
deadline = time.time() + TIMEOUT
hits = 0
while time.time() < deadline:
    time.sleep(3)
    try:
        d = s.recv(4096)
    except socket.timeout:
        continue
    if not d:
        print("closed")
        break
    print("<<", d)
    if b"T05" in d or b"S05" in d:
        g = cmd(b"g", 2.0)
        txt = g.split(b"$")[-1].split(b"#")[0]
        try:
            raw = bytes.fromhex(txt.decode())
            regs = struct.unpack("<16I", raw[:64])
            print(f"HIT PC={regs[15]:#010x} R0={regs[0]:#x} R4={regs[4]:#x} "
                  f"R5={regs[5]:#x} LR={regs[14]:#010x}")
        except Exception as e:
            print("parse fail", e)
        hits += 1
        s.sendall(b"$c#63")
        print(">> continue")
print("hits:", hits)
s.close()
