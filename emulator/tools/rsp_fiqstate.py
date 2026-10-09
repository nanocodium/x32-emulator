#!/usr/bin/env python3
"""Dump FIQ streaming-engine + CSPI1 + AVIC state, then watch key BPs."""
import socket
import struct
import sys
import time

window = int(sys.argv[1]) if len(sys.argv) > 1 else 20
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


def packet(p):
    return b"$" + p + b"#" + (b"%02x" % (sum(p) & 0xFF))


def recv(wait=0.2):
    time.sleep(wait)
    out = b""
    end = time.time() + 3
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


def cmd(p, wait=0.2):
    s.sendall(packet(p))
    return recv(wait)


def rd32(a):
    out = cmd(b"m%x,4" % a)
    txt = out.split(b"$")[-1].split(b"#")[0]
    try:
        return struct.unpack("<I", bytes.fromhex(txt.decode()))[0]
    except Exception:
        return None


def regs():
    g = cmd(b"g")
    txt = g.split(b"$")[-1].split(b"#")[0]
    raw = bytes.fromhex(txt.decode())
    r = struct.unpack("<16I", raw[:64])
    cpsr = struct.unpack("<I", raw[-4:])[0] if len(raw) >= 68 else None
    return r, cpsr


cmd(b"?")
r, cpsr = regs()
print("PC=%08x LR=%08x CPSR(last word)=%s" % (r[15], r[14],
      hex(cpsr) if cpsr is not None else "?"))
for name, a in (("fiq_state[220]", 0x80000220), ("list_start[224]", 0x80000224),
                ("desc_ptr[228]", 0x80000228), ("flag 801a8f08", 0x801A8F08),
                ("CSPI1 CONREG", 0x43FA4008), ("CSPI1 INTREG", 0x43FA400C),
                ("CSPI1 STAT", 0x43FA4014), ("CSPI1 TEST", 0x43FA401C),
                ("AVIC INTCNTL", 0x68000000), ("AVIC INTENABLEL", 0x68000014),
                ("AVIC INTTYPEL", 0x6800001C), ("AVIC FIPNDL", 0x68000064)):
    v = rd32(a)
    print("  %-16s @%08x = %s" % (name, a, "%08x" % v if v is not None else "?"))
dp = rd32(0x80000228)
if dp:
    print("  descriptor @desc_ptr-16..+32:")
    for k in range(-4, 8):
        a = dp + 4 * k
        v = rd32(a)
        print("    %08x: %s" % (a, "%08x" % v if v is not None else "?"))

bps = [0x80135674, 0x801356AC, 0x80135720, 0x800000D4]
for b in bps:
    cmd(b"Z0,%x,4" % b)
s.sendall(packet(b"c"))
deadline = time.time() + window
hits = 0
while time.time() < deadline:
    out = recv(0.2)
    if not out or (b"T05" not in out and b"S05" not in out):
        continue
    hits += 1
    rr, _ = regs()
    print("[%d] PC=%08x LR=%08x r0=%08x" % (hits, rr[15], rr[14], rr[0]),
          flush=True)
    if hits > 40:
        break
    s.sendall(packet(b"c"))
for b in bps:
    cmd(b"z0,%x,4" % b)
s.sendall(packet(b"D"))
time.sleep(0.3)
print("done hits", hits)
