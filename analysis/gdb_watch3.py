#!/usr/bin/env python3
"""Clean watchpoint run: 1 verify read, arm Z2, flip src->0, 90s await,
immediate regs+code+stack dump on hit, remove watch. NO continue (HMP after)."""
import socket
import struct
import sys
import time

PTR = 0x81d62258

s = socket.create_connection(("127.0.0.1", 1234), timeout=5)
s.settimeout(8)

def packet(p: bytes) -> bytes:
    return b"$" + p + b"#" + (b"%02x" % (sum(p) & 0xFF))

def recv_reply(wait=8):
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

def cmd(p, wait=8):
    s.sendall(packet(p))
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

v = readmem(PTR, 4)
print("payload: %s" % (" ".join("%05x" % x for x in v) if v else "UNREADABLE"), flush=True)
if v is None:
    sys.exit(2)
print("Z2: %r" % cmd(b"Z2,%x,4" % PTR)[:40], flush=True)

def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)
o = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
o.bind(("0.0.0.0", 0))
newsrc = 0 if v[0] == 0x99152 else 1
o.sendto(pad4(b"/ch/01/config/source\x00") + pad4(b",i\x00") + struct.pack(">i", newsrc), ("127.0.0.1", 10023))
t_send = time.time()
print("flip src=%d sent" % newsrc, flush=True)

stop = b""
end = time.time() + 90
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
print("HIT after %.1fs: %r" % (time.time() - t_send, stop[:160]), flush=True)
if b"T05" not in stop:
    print("no hit in 90s; removing watch", flush=True)
    print("z2: %r" % cmd(b"z2,%x,4" % PTR)[:40], flush=True)
    s.close()
    sys.exit(0)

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
if regs:
    names = ["r%d" % i for i in range(13)] + ["sp", "lr", "pc"]
    for nm, val in zip(names, regs):
        print("  %s=%08x" % (nm, val), flush=True)
    pc, sp, lr = regs[15], regs[13], regs[14]
    code = readmem(pc - 16, 20)
    if code:
        print("code @pc-16:", flush=True)
        for k, w in enumerate(code):
            print("  %08x: %08x%s" % (pc - 16 + k*4, w, " <-- pc" if pc - 16 + k*4 == pc else ""), flush=True)
    st = readmem(sp, 24)
    if st is not None:
        print("stack:", flush=True)
        st = list(st)
        for k in range(0, 24, 4):
            print("  %08x: %08x %08x %08x %08x" % (sp + k*4, st[k], st[k+1], st[k+2], st[k+3]), flush=True)
    print("lr=%08x" % lr, flush=True)
print("z2: %r" % cmd(b"z2,%x,4" % PTR)[:40], flush=True)
print("done-paused", flush=True)
s.close()
