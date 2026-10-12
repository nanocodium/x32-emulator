#!/usr/bin/env python3
"""Clean builder observation: NO '?' (it pauses the VM!). Set Z0 exec BPs,
self-trigger source flips, await real hits. Ends paused-if-hit (HMP cont after)."""
import socket
import struct
import sys
import time

BPS = [0x8003561C, 0x80035724]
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

for bp in BPS:
    print("bp %08x: %r" % (bp, cmd(("Z0,%x,4" % bp).encode())[:40]), flush=True)

def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)

o = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
o.bind(("0.0.0.0", 0))

def flip(src):
    o.sendto(pad4(b"/ch/01/config/source\x00") + pad4(b",i\x00") + struct.pack(">i", src), ("127.0.0.1", 10023))
    print("flip src=%d sent" % src, flush=True)

names = {0x8003561C: "ENTRY", 0x80035724: "TST"}
flips = [(5, 1), (25, 0), (45, 1)]
hits = 0
t0 = time.time()
end = t0 + 60
s.settimeout(4)
fi = 0
while time.time() < end and hits < 20:
    if fi < len(flips) and time.time() - t0 >= flips[fi][0]:
        flip(flips[fi][1])
        fi += 1
    try:
        d = s.recv(65536)
        if d:
            try:
                s.sendall(b"+")
            except OSError:
                pass
            if b"T05" in d or b"S05" in d:
                hits += 1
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
                    print("[%d] %s pc=%08x r5=%08x r8=%08x lr=%08x sp=%08x" % (
                        hits, names.get(regs[15] & ~1, "?"), regs[15], regs[5], regs[8], regs[14], regs[13]), flush=True)
                else:
                    print("[%d] stop (regs unreadable): %r" % (hits, d[:80]), flush=True)
                s.sendall(packet(b"c"))
    except socket.timeout:
        pass
print("hits=%d (VM %s)" % (hits, "PAUSED on hit - HMP cont needed" if hits else "still running"), flush=True)
for bp in BPS:
    cmd(("z0,%x,4" % bp).encode())
print("bps removed; done", flush=True)
s.close()
