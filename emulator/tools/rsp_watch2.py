#!/usr/bin/env python3
"""Simple gdbstub write-watchpoint client (blocking, sleep-based).

Usage: rsp_watch2.py <addr_hex> <len> <timeout_s> [port]
"""
import socket
import struct
import sys
import time

ADDR = int(sys.argv[1], 16)
LEN = int(sys.argv[2])
TIMEOUT = float(sys.argv[3])
PORT = int(sys.argv[4]) if len(sys.argv) > 4 else 1234


def send(s, payload):
    s.sendall(b"$" + payload + b"#" + bytes([sum(payload) & 0xFF]))


def recv_reply(s, wait):
    time.sleep(wait)
    s.settimeout(1)
    out = b""
    end = time.time() + 2
    while time.time() < end:
        try:
            c = s.recv(4096)
            if not c:
                break
            out += c
        except socket.timeout:
            break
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

time.sleep(1.0)
send(s, b"?")
print("initial:", recv_reply(s, 1.5))
send(s, f"Z2,{ADDR:x},{LEN}".encode())
print("insert:", recv_reply(s, 1.0))
send(s, b"c")

deadline = time.time() + TIMEOUT
hits = 0
while time.time() < deadline:
    r = recv_reply(s, 1.5)
    if not r:
        continue
    print("stop:", r)
    send(s, b"g")
    g = recv_reply(s, 1.0)
    txt = g.split(b"$")[-1].split(b"#")[0]
    try:
        raw = bytes.fromhex(txt.decode())
        regs = struct.unpack("<16I", raw[:64])
        print(f"  PC={regs[15]:#010x} R0={regs[0]:#x} R4={regs[4]:#x} R5={regs[5]:#x} LR={regs[14]:#010x}")
    except Exception as e:
        print("  parse fail:", e, txt[:60])
    hits += 1
    send(s, b"c")
print("hits:", hits)
send(s, b"D")
s.close()
