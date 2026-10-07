#!/usr/bin/env python3
"""N-breakpoint probe: rsp_bpn.py <seconds> <bp1> [bp2 ...]
Sets all breakpoints, continues, reports hits with regs. Detach at end."""
import socket
import struct
import sys
import time

window = int(sys.argv[1])
bps = [int(a, 16) for a in sys.argv[2:]]

for _ in range(120):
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


def getregs():
    g = cmd(b"g")
    txt = g.split(b"$")[-1].split(b"#")[0]
    try:
        raw = bytes.fromhex(txt.decode())
        return struct.unpack("<16I", raw[:64])
    except Exception:
        return None


time.sleep(0.5)
cmd(b"?")
for bp in bps:
    r = cmd(f"Z0,{bp:x},4".encode())
    print(f"bp {bp:#x}: {'OK' if b'OK' in r else r[:40]}", flush=True)
s.sendall(packet(b"c"))

names = {bp: f"BP{bp:#x}" for bp in bps}
deadline = time.time() + window
hits = 0
while time.time() < deadline:
    out = recv_reply(0.2)
    if not out or (b"T05" not in out and b"S05" not in out):
        continue
    hits += 1
    r = getregs()
    if r:
        print(f"[{hits}] PC={r[15]:#010x} r0={r[0]:#010x} r1={r[1]:#010x} "
              f"r2={r[2]:#010x} lr={r[14]:#010x}", flush=True)
    s.sendall(packet(b"c"))

for bp in bps:
    cmd(f"z0,{bp:x},4".encode())
s.sendall(packet(b"D"))
time.sleep(0.3)
s.close()
print("done, hits:", hits)
