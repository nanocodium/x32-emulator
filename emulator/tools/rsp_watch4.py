#!/usr/bin/env python3
"""Write-watchpoint client with generous waits (matches the working handshake).

Usage: rsp_watch4.py <addr_hex> <len> <timeout_s>
"""
import socket
import struct
import sys
import time

ADDR = int(sys.argv[1], 16)
LEN = int(sys.argv[2])
TIMEOUT = float(sys.argv[3])
PORT = 1234


def send(s, payload):
    pkt = b"$" + payload + b"#" + bytes([sum(payload) & 0xFF])
    s.sendall(pkt)
    print(f">> {pkt!r}")


def recv_wait(s, seconds):
    s.settimeout(1.0)
    out = b""
    end = time.time() + seconds
    while time.time() < end:
        try:
            c = s.recv(4096)
            if not c:
                break
            out += c
            # keep collecting a little longer, then return
            end = min(end, time.time() + 0.5)
        except socket.timeout:
            continue
    print(f"<< {out!r}")
    return out


for _ in range(60):
    try:
        s = socket.create_connection(("127.0.0.1", PORT), timeout=2)
        break
    except OSError:
        time.sleep(0.5)
else:
    print("no connect")
    sys.exit(1)

time.sleep(2.0)
send(s, b"?")
recv_wait(s, 10)

send(s, f"Z2,{ADDR:x},{LEN}".encode())
r = recv_wait(s, 6)
if b"OK" not in r:
    print("watchpoint insert did not return OK; continuing anyway")

send(s, b"c")
deadline = time.time() + TIMEOUT
hits = 0
while time.time() < deadline:
    r = recv_wait(s, 3)
    if not r:
        continue
    if b"OK" in r and len(r) < 8:
        continue
    # stop reply -> read registers
    send(s, b"g")
    g = recv_wait(s, 4)
    txt = g.split(b"$")[-1].split(b"#")[0]
    try:
        raw = bytes.fromhex(txt.decode())
        regs = struct.unpack("<16I", raw[:64])
        print(f"HIT PC={regs[15]:#010x} R0={regs[0]:#x} R4={regs[4]:#x} "
              f"R5={regs[5]:#x} LR={regs[14]:#010x}")
    except Exception as e:
        print("parse fail", e, txt[:64])
    hits += 1
    send(s, b"c")
print("hits:", hits)
s.close()
