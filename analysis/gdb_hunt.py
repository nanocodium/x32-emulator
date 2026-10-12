#!/usr/bin/env python3
"""Hunt e0e32 descriptor + ARM RAM payload. READ-ONLY."""
import socket
import struct
import time

s = socket.create_connection(("127.0.0.1", 1234), timeout=5)
s.settimeout(10)

def packet(payload: bytes) -> bytes:
    return b"$" + payload + b"#" + (b"%02x" % (sum(payload) & 0xFF))

def recv_reply():
    out = b""
    end = time.time() + 6
    while time.time() < end:
        try:
            d = s.recv(65536)
            if not d:
                break
            out += d
            end = time.time() + 0.3
        except socket.timeout:
            break
    if out:
        try:
            s.sendall(b"+")
        except OSError:
            pass
    return out

def cmd(payload):
    s.sendall(packet(payload))
    return recv_reply()

def readmem(addr, nwords):
    res = []
    # chunk 32 words per request
    for off in range(0, nwords, 32):
        n = min(32, nwords - off)
        r = cmd(b"m%x,%x" % (addr + off*4, n*4))
        got = None
        for p in r.split(b"$"):
            q = p.split(b"#")[0]
            if not q or q.startswith(b"E") or q.startswith(b"T05") or q.startswith(b"S05"):
                continue
            try:
                raw = bytes.fromhex(q.decode())
            except Exception:
                continue
            if len(raw) >= 4*n:
                got = struct.unpack("<%dI" % n, raw[:4*n])
                break
        if got is None:
            return None if not res else res
        res.extend(got)
    return res

print("== descriptor table scan 0x8014B438 +0x800 ==", flush=True)
desc = readmem(0x8014B438, 512)
if desc is None:
    print("UNREADABLE", flush=True)
else:
    targets = {0x000e0e32:"e0e32", 0x000e0b45:"e0b45", 0x000e0d39:"e0d39",
               0x000e0aa2:"e0aa2", 0x000c088c:"c088c", 0x000c19c4:"c19c4",
               0x000c1a14:"c1a14", 0x000999e2:"999e2"}
    for i, w in enumerate(desc):
        if w in targets:
            ctx = " ".join("%08x" % x for x in desc[max(0,i-2):i+6])
            print("off %3d (addr %08x): %s  <-- %s" % (i, 0x8014B438+i*4, ctx, targets[w]), flush=True)

print("== heap pointers ==", flush=True)
for a in (0x801a8f0c, 0x801a91ec, 0x80000144, 0x800001a0, 0x800001e8):
    v = readmem(a, 16)
    print("%08x: %s" % (a, " ".join("%08x" % x for x in v) if v else "UNREADABLE"), flush=True)

print("== hunt payload pattern near heap ==", flush=True)
# search 0x801a8000..0x801aa000 for [99152 99152 99cdc ...] word pairs
base, size = 0x801a8000, 0x2000
mem = readmem(base, size//4)
if mem:
    for i in range(len(mem)-6):
        if mem[i]==0x99152 and mem[i+1]==0x99152 and mem[i+2] in (0x99cdc,0x99cdb,0x99153):
            print("payload candidate @ %08x: %s" % (base+i*4, " ".join("%05x" % x for x in mem[i:i+6])), flush=True)
    print("scan done", flush=True)
else:
    print("heap scan unreadable", flush=True)
s.close()
print("done", flush=True)
