#!/usr/bin/env python3
"""Working gdbstub client (ASCII hex checksums, acks) for a write watchpoint."""
import socket
import struct
import sys
import time

port = int(sys.argv[1]) if len(sys.argv) > 1 else 1234
for _ in range(60):
    try:
        s = socket.create_connection(("127.0.0.1", port), timeout=2)
        break
    except OSError:
        time.sleep(0.5)
else:
    print("no connect")
    sys.exit(1)

s.settimeout(6)
time.sleep(1)


def packet(payload: bytes) -> bytes:
    return b"$" + payload + b"#" + (b"%02x" % (sum(payload) & 0xFF))


def cmd(payload, wait=1.5):
    s.sendall(packet(payload))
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
    print(f">> {payload!r}  << {out!r}")
    return out


cmd(b"?")
cmd(b"Z2,801a7b80,1")
s.sendall(packet(b"c"))
print(">> continue")
for i in range(10):
    time.sleep(3)
    out = b""
    end = time.time() + 4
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
        print(f"[{i}] << {out!r}")
        if b"T05" in out or b"S05" in out:
            g = cmd(b"g")
            txt = g.split(b"$")[-1].split(b"#")[0]
            try:
                raw = bytes.fromhex(txt.decode())
                regs = struct.unpack("<16I", raw[:64])
                print(f"HIT PC={regs[15]:#010x} R0={regs[0]:#x} R4={regs[4]:#x} "
                      f"R5={regs[5]:#x} LR={regs[14]:#010x}")
            except Exception as e:
                print("parse fail", e)
            s.sendall(packet(b"c"))
s.sendall(packet(b"D"))
time.sleep(0.5)
s.close()
print("done")
