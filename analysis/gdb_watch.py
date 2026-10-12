#!/usr/bin/env python3
"""Watchpoint e0e32-payload+0x00 in ARM RAM, flip CH1 source, catch writer.
Steps: find e0e32 ptr via queue scan -> Z2 watch -> OSC src=0 -> await T05
-> dump regs+stack -> remove watch -> continue. Prints everything.
"""
import socket
import struct
import sys
import time

GDB = ("127.0.0.1", 1234)
OSC = ("127.0.0.1", 10023)

s = socket.create_connection(GDB, timeout=5)
s.settimeout(20)

def packet(payload: bytes) -> bytes:
    return b"$" + payload + b"#" + (b"%02x" % (sum(payload) & 0xFF))

def recv_reply(wait=8):
    out = b""
    end = time.time() + wait
    while time.time() < end:
        try:
            d = s.recv(262144)
            if not d:
                break
            out += d
            if len(d) < 262144:
                end = min(end, time.time() + 0.4)
        except socket.timeout:
            break
    if out:
        try:
            s.sendall(b"+")
        except OSError:
            pass
    return out

def cmd(payload, wait=8):
    s.sendall(packet(payload))
    return recv_reply(wait)

def readmem(addr, nwords):
    res = []
    for off in range(0, nwords, 128):
        n = min(128, nwords - off)
        r = cmd(b"m%x,%x" % (addr + off*4, n*4))
        got = None
        for p in r.split(b"$"):
            q = p.split(b"#")[0]
            if not q or q.startswith(b"E"):
                continue
            if q.startswith(b"T05") or q.startswith(b"S05"):
                print("STOP during read: " + q[:120].decode(errors="replace"), flush=True)
                continue
            try:
                raw = bytes.fromhex(q.decode())
            except Exception:
                continue
            if len(raw) >= 4*n:
                got = struct.unpack("<%dI" % n, raw[:4*n])
                break
        if got is None:
            return None
        res.extend(got)
    return res

# 1. scan queue for e0e32 entry
q = readmem(0x801a8f0c, 256)
e0e32_ptr = None
if q:
    for e in range(64):
        ptr, dsp, cnt, cfg = q[e*4:e*4+4]
        if dsp == 0x000e0e32:
            e0e32_ptr = ptr
            print("e0e32 entry slot%02d ptr=%08x cnt=%x cfg=%08x" % (e, ptr, cnt, cfg), flush=True)
            break
if e0e32_ptr is None:
    v = readmem(0x81d62258, 4)
    if v and v[0] == 0x99152 and v[1] == 0x99152 and v[2] in (0x99cdc, 0x99cdb, 0x99153):
        e0e32_ptr = 0x81d62258
        print("queue scan missed; fallback to stable buffer 81d62258", flush=True)
    else:
        print("e0e32 entry NOT FOUND in queue; abort", flush=True)
        sys.exit(2)
v = readmem(e0e32_ptr, 4)
print("payload head: %s" % (" ".join("%05x" % x for x in v) if v else "UNREADABLE"), flush=True)

# 2. set write watchpoint
r = cmd(b"Z2,%x,4" % e0e32_ptr)
print("Z2 reply: %r" % r[:80], flush=True)
if b"OK" not in r:
    print("watchpoint unsupported; abort", flush=True)
    sys.exit(3)

# 3. send OSC source flip (src=0) after 1s
def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)
time.sleep(1.0)
o = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
o.bind(("0.0.0.0", 0))
o.settimeout(2.0)
addr = b"/ch/01/config/source\x00"
body = pad4(addr) + pad4(b",i\x00") + struct.pack(">i", 0)
o.sendto(body, OSC)
print("OSC flip sent (src=0)", flush=True)

# 4. await stop (up to 60s)
stop = b""
end = time.time() + 60
s.settimeout(5)
while time.time() < end:
    try:
        d = s.recv(262144)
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

# 5. regs + stack
r = cmd(b"g")
regs = None
for p in r.split(b"$"):
    q2 = p.split(b"#")[0]
    if not q2 or q2.startswith(b"E") or q2.startswith(b"T"):
        continue
    try:
        raw = bytes.fromhex(q2.decode())
    except Exception:
        continue
    if len(raw) >= 64:
        regs = struct.unpack("<16I", raw[:64])
        break
if regs:
    names = ["r%d" % i for i in range(13)] + ["sp", "lr", "pc"]
    for nm, val in zip(names, regs):
        print("  %s=%08x" % (nm, val), flush=True)
    sp = regs[13]
    st = readmem(sp, 32)
    if st:
        print("stack @%08x:" % sp, flush=True)
        for k in range(0, 32, 4):
            print("  %08x: %08x %08x %08x %08x" % (sp + k*4, st[k], st[k+1], st[k+2], st[k+3]), flush=True)

# 6. remove watch, continue
print("z2 reply: %r" % cmd(b"z2,%x,4" % e0e32_ptr)[:40], flush=True)
s.sendall(packet(b"c"))
print("continued", flush=True)
s.close()
