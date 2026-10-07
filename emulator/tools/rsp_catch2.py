#!/usr/bin/env python3
"""Catch panic, dump reason string + stack via gdbstub m packets."""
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
    print(f">> {payload!r}  << {out[:120]!r}")
    return out


def read_mem(addr, length):
    out = cmd(f"m{addr:x},{length:x}".encode())
    txt = out.split(b"$")[-1].split(b"#")[0]
    try:
        return bytes.fromhex(txt.decode())
    except Exception:
        return b""


time.sleep(0.5)
cmd(b"?")
cmd(b"Z0,80133b0c,4")
cmd(b"Z0,80133b90,4")
s.sendall(packet(b"c"))
print(">> continue, waiting for panic ...")

deadline = time.time() + 150
hit = False
while time.time() < deadline:
    out = recv_reply(0.2)
    if not out:
        continue
    print("<<", out)
    if b"T05" in out or b"S05" in out:
        hit = True
        break

if hit:
    g = cmd(b"g", 0.5)
    txt = g.split(b"$")[-1].split(b"#")[0]
    raw = bytes.fromhex(txt.decode())
    r = struct.unpack("<16I", raw[:64])
    print(f"PC={r[15]:#010x} r0={r[0]:#010x} sp={r[13]:#010x} lr={r[14]:#010x}")

    buf = read_mem(r[0], 0x100)
    print("reason string bytes:", buf)
    z = buf.find(b"\x00")
    print("reason string:", buf[:z if z >= 0 else len(buf)].decode(errors="replace"))

    stk = read_mem(r[13], 0x100)
    words = [struct.unpack_from("<I", stk, i)[0] for i in range(0, len(stk), 4)]
    print("stack words:")
    for i, w in enumerate(words):
        mark = " <code>" if 0x80000000 <= w < 0x80170000 else ""
        print(f"  sp+{i*4:#04x}: {w:#010x}{mark}")

s.sendall(packet(b"D"))
time.sleep(0.3)
s.close()
print("done")
