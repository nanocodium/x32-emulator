#!/usr/bin/env python3
"""Forensics on halted target: regs, code @pc, stack, payload. NO continue."""
import socket
import struct
import sys
import time

s = socket.create_connection(("127.0.0.1", 1234), timeout=5)
s.settimeout(10)

def packet(payload: bytes) -> bytes:
    return b"$" + payload + b"#" + (b"%02x" % (sum(payload) & 0xFF))

def recv_reply(wait=10):
    out = b""
    end = time.time() + wait
    while time.time() < end:
        try:
            d = s.recv(65536)
            if not d:
                break
            out += d
            if len(d) < 65536:
                end = min(end, time.time() + 0.3)
        except socket.timeout:
            break
    if out:
        try:
            s.sendall(b"+")
        except OSError:
            pass
    return out

def cmd(payload, wait=10):
    s.sendall(packet(payload))
    return recv_reply(wait)

def readmem(addr, nwords):
    r = cmd(b"m%x,%x" % (addr, nwords * 4))
    for p in r.split(b"$"):
        q = p.split(b"#")[0]
        if not q or q.startswith(b"E") or q.startswith(b"T05") or q.startswith(b"S05"):
            continue
        try:
            raw = bytes.fromhex(q.decode())
        except Exception:
            continue
        if len(raw) >= 4 * nwords:
            return struct.unpack("<%dI" % nwords, raw[:4 * nwords])
    return None

print("status: %r" % cmd(b"?", wait=4)[:60], flush=True)
r = cmd(b"g")
regs = None
for p in r.split(b"$"):
    q = p.split(b"#")[0]
    if not q or q.startswith(b"E") or q.startswith(b"T"):
        continue
    try:
        raw = bytes.fromhex(q.decode())
    except Exception:
        continue
    if len(raw) >= 64:
        regs = struct.unpack("<16I", raw[:64])
        break
if not regs:
    print("regs unreadable", flush=True)
    sys.exit(2)
names = ["r%d" % i for i in range(13)] + ["sp", "lr", "pc"]
for nm, val in zip(names, regs):
    print("  %s=%08x" % (nm, val), flush=True)
pc, sp, lr = regs[15], regs[13], regs[14]
print("== code @pc-8..pc+40 ==", flush=True)
code = readmem(pc - 8, 14)
if code:
    for k, w in enumerate(code):
        print("  %08x: %08x" % (pc - 8 + k*4, w), flush=True)
print("== stack 32w ==", flush=True)
st = readmem(sp, 32)
if st:
    for k in range(0, 32, 4):
        print("  %08x: %08x %08x %08x %08x" % (sp + k*4, st[k], st[k+1], st[k+2], st[k+3]), flush=True)
print("== lr vicinity (lr-8..lr+24) ==", flush=True)
lc = readmem(lr - 8, 9)
if lc:
    for k, w in enumerate(lc):
        print("  %08x: %08x" % (lr - 8 + k*4, w), flush=True)
else:
    print("  lr vicinity unreadable (lr=%08x)" % lr, flush=True)
print("done-no-continue", flush=True)
s.close()
