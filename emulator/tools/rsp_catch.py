#!/usr/bin/env python3
"""Breakpoint client: catch panic entry 0x80133b90, report caller (LR) + regs."""
import socket
import struct
import sys
import time

for _ in range(60):
    try:
        s = socket.create_connection(("127.0.0.1", 1234), timeout=2)
        break
    except OSError:
        time.sleep(0.5)
else:
    print("no connect")
    sys.exit(1)

s.settimeout(6)


def packet(payload: bytes) -> bytes:
    return b"$" + payload + b"#" + (b"%02x" % (sum(payload) & 0xFF))


def recv_reply(wait=1.0):
    time.sleep(wait)
    out = b""
    end = time.time() + 6
    while time.time() < end:
        try:
            d = s.recv(4096)
            if not d:
                break
            out += d
            end = time.time() + 0.3
        except socket.timeout:
            break
    if out:
        s.sendall(b"+")
    return out


def cmd(payload, wait=1.0):
    s.sendall(packet(payload))
    out = recv_reply(wait)
    print(f">> {payload!r}  << {out!r}")
    return out


time.sleep(0.5)
cmd(b"?")

print("--- set breakpoints ---")
cmd(b"Z0,80133b90,4")
cmd(b"Z0,80133b0c,4")
cmd(b"Z0,80133bc0,4")
s.sendall(packet(b"c"))
print(">> continue, waiting for panic ...")

deadline = time.time() + 40
while time.time() < deadline:
    out = recv_reply(0.2)
    if not out:
        continue
    print("<<", out)
    if b"T05" in out or b"S05" in out:
        pc_str = out.split(b";")[0][-8:]
        g = cmd(b"g", 0.5)
        txt = g.split(b"$")[-1].split(b"#")[0]
        try:
            raw = bytes.fromhex(txt.decode())
            r = struct.unpack("<16I", raw[:64])
            print(f"HIT at PC={r[15]:#010x} (stub says {pc_str})")
            print(f"  r0={r[0]:#010x} r1={r[1]:#010x} r2={r[2]:#010x} r3={r[3]:#010x}")
            print(f"  r4={r[4]:#010x} r5={r[5]:#010x} r6={r[6]:#010x} r7={r[7]:#010x}")
            print(f"  r8={r[8]:#010x} sb={r[9]:#010x} sl={r[10]:#010x} fp={r[11]:#010x}")
            print(f"  ip={r[12]:#010x} sp={r[13]:#010x} lr={r[14]:#010x}")
        except Exception as e:
            print("parse fail", e)
        break
s.sendall(packet(b"D"))
time.sleep(0.3)
s.close()
print("done")
