#!/usr/bin/env python3
"""Watchpoint e0e32-payload+0 (fast path): status check, stale cleanup,
victim regs if already halted, else arm Z2 + OSC flip + await.
Budget: fits in ~200s even with slow RSP.
"""
import socket
import struct
import sys
import time

GDB = ("127.0.0.1", 1234)
OSC = ("127.0.0.1", 10023)
PTR = 0x81d62258

s = socket.create_connection(GDB, timeout=5)
s.settimeout(6)

def packet(payload: bytes) -> bytes:
    return b"$" + payload + b"#" + (b"%02x" % (sum(payload) & 0xFF))

def recv_reply(wait=6):
    out = b""
    end = time.time() + wait
    while time.time() < end:
        try:
            d = s.recv(262144)
            if not d:
                break
            out += d
            if len(d) < 262144:
                end = min(end, time.time() + 0.3)
        except socket.timeout:
            break
    if out:
        try:
            s.sendall(b"+")
        except OSError:
            pass
    return out

def cmd(payload, wait=6):
    s.sendall(packet(payload))
    return recv_reply(wait)

def readmem(addr, nwords):
    r = cmd(b"m%x,%x" % (addr, nwords * 4))
    for p in r.split(b"$"):
        q = p.split(b"#")[0]
        if not q or q.startswith(b"E"):
            continue
        if q.startswith(b"T05") or q.startswith(b"S05"):
            return ("STOP", q[:100])
        try:
            raw = bytes.fromhex(q.decode())
        except Exception:
            continue
        if len(raw) >= 4 * nwords:
            return struct.unpack("<%dI" % nwords, raw[:4 * nwords])
    return None

def dump_regs():
    r = cmd(b"g")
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
            names = ["r%d" % i for i in range(13)] + ["sp", "lr", "pc"]
            for nm, val in zip(names, regs):
                print("  %s=%08x" % (nm, val), flush=True)
            return regs
    print("  regs unreadable", flush=True)
    return None

def dump_stack(sp, n=16):
    st = readmem(sp, n)
    if isinstance(st, tuple):
        print("  stack read: %r" % (st,), flush=True)
        return
    if st:
        for k in range(0, n, 4):
            print("  %08x: %08x %08x %08x %08x" % (sp + k*4, st[k], st[k+1], st[k+2], st[k+3]), flush=True)

print("== status ==", flush=True)
st = cmd(b"?", wait=4)
print("status: %r" % st[:120], flush=True)
halted = b"T05" in st

print("== remove stale watch ==", flush=True)
print("z2: %r" % cmd(b"z2,%x,4" % PTR)[:60], flush=True)

if halted:
    print("== TARGET WAS HALTED: dumping regs (possible watchpoint hit!) ==", flush=True)
    regs = dump_regs()
    if regs:
        dump_stack(regs[13])
    print("== continue ==", flush=True)
    s.sendall(packet(b"c"))
    time.sleep(1.0)

print("== verify payload ==", flush=True)
v = readmem(PTR, 4)
if isinstance(v, tuple):
    print("stop during verify: %r; dumping regs" % (v[1],), flush=True)
    regs = dump_regs()
    if regs:
        dump_stack(regs[13])
    s.sendall(packet(b"c"))
    s.close()
    print("done-halted", flush=True)
    sys.exit(0)
print("payload: %s" % (" ".join("%05x" % x for x in v) if v else "UNREADABLE"), flush=True)
if v is None:
    sys.exit(2)

print("== arm Z2 ==", flush=True)
print("Z2: %r" % cmd(b"Z2,%x,4" % PTR)[:60], flush=True)

def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)
time.sleep(0.5)
o = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
o.bind(("0.0.0.0", 0))
cur = v[0]
newsrc = 0 if cur == 0x99152 else 1
body = pad4(b"/ch/01/config/source\x00") + pad4(b",i\x00") + struct.pack(">i", newsrc)
o.sendto(body, OSC)
print("OSC flip sent (src=%d, was %05x)" % (newsrc, cur), flush=True)

print("== await 45s ==", flush=True)
stop = b""
end = time.time() + 45
s.settimeout(5)
while time.time() < end:
    try:
        d = s.recv(65536)
        if not d:
            break
        stop += d
        try:
            s.sendall(b"+")
        except OSError:
            pass
        if b"T05" in stop:
            break
    except socket.timeout:
        pass
print("STOP: %r" % stop[:200], flush=True)
if b"T05" in stop:
    regs = dump_regs()
    if regs:
        dump_stack(regs[13])
print("z2 rm: %r" % cmd(b"z2,%x,4" % PTR)[:40], flush=True)
s.sendall(packet(b"c"))
print("continued; done", flush=True)
s.close()
