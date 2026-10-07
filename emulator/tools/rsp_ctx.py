#!/usr/bin/env python3
"""At 0x8011d060, dump: file name from handle->entry, cipher ctx contents, data buf."""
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


def recv_reply(wait=0.2):
    time.sleep(wait)
    out = b""
    end = time.time() + 4
    while time.time() < end:
        try:
            d = s.recv(8192)
            if not d:
                break
            out += d
            end = time.time() + 0.2
        except socket.timeout:
            break
    if out:
        s.sendall(b"+")
    return out


def cmd(payload, wait=0.2):
    s.sendall(packet(payload))
    return recv_reply(wait)


def read_mem(addr, length):
    out = cmd(f"m{addr:x},{length:x}".encode())
    txt = out.split(b"$")[-1].split(b"#")[0]
    try:
        return bytes.fromhex(txt.decode())
    except Exception:
        return b""


def rd32(addr):
    d = read_mem(addr, 4)
    return struct.unpack("<I", d)[0] if len(d) == 4 else None


def getregs():
    g = cmd(b"g")
    txt = g.split(b"$")[-1].split(b"#")[0]
    try:
        raw = bytes.fromhex(txt.decode())
        return struct.unpack("<16I", raw[:64])
    except Exception:
        return None


time.sleep(0.5)
print("stop:", cmd(b"?"))
print("bp:", cmd(b"Z0,8011d060,4"))
s.sendall(packet(b"c"))
print(">> continue")

deadline = time.time() + 50
hits = 0
while time.time() < deadline and hits < 3:
    out = recv_reply(0.2)
    if not out or (b"T05" not in out and b"S05" not in out):
        continue
    hits += 1
    r = getregs()
    if not r:
        continue
    pc, buf = r[15], r[1]
    print(f"[{hits}] PC={pc:#x} r1(buf)={buf:#x}")
    if pc == 0x8011D060:
        handle = buf - 8
        entry = rd32(handle)
        print(f"      handle={handle:#x} entry={entry:#x}")
        if entry:
            nm = read_mem(entry, 48)
            z = nm.find(b"\x00")
            print(f"      name={nm[:z if z>=0 else 40]!r}")
            start, size = struct.unpack("<II", read_mem(entry + 0x58, 8))
            print(f"      start={start} size={size}")
        ctx = rd32(handle + 0x1008)
        print(f"      ctx={ctx:#x}")
        if ctx and 0x80000000 <= ctx < 0x80400000:
            words = struct.unpack("<10I", read_mem(ctx, 40))
            print(f"      ctx words: rounds={words[0]} key={[hex(w) for w in words[1:5]]} "
                  f"base={[hex(w) for w in words[5:9]]} seed={words[9]}")
    s.sendall(packet(b"c"))

s.sendall(packet(b"D"))
time.sleep(0.3)
s.close()
print("done, hits:", hits)
