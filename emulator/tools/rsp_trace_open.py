#!/usr/bin/env python3
"""Trace corefs open/lookup by name to find the failure point."""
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

bps = [
    0x8011CEB8,  # fios_userfs open(name) entry
    0x8011CF0C,  # name not found
    0x8011CF20,  # name found
    0x8011D044,  # after read, before decrypt/hash
    0x8011D080,  # hash compare result
    0x8011C664,  # open error return
    0x80133B0C,  # panic log
]
for bp in bps:
    print(f"bp {bp:#x}:", cmd(f"Z0,{bp:x},4".encode()))

s.sendall(packet(b"c"))
print(">> continue")

names = {
    0x8011CEB8: "open()",
    0x8011CF0C: "not-found",
    0x8011CF20: "found",
    0x8011D044: "post-read",
    0x8011D080: "hash-check",
    0x8011C664: "open-error-ret",
    0x80133B0C: "PANIC",
}

deadline = time.time() + 45
hits = 0
while time.time() < deadline and hits < 80:
    out = recv_reply(0.2)
    if not out:
        continue
    if b"T05" not in out and b"S05" not in out:
        continue
    hits += 1
    r = getregs()
    if not r:
        continue
    pc = r[15]
    tag = names.get(pc, "?")
    print(f"[{hits}] PC={pc:#010x} {tag} r0={r[0]:#x} r1={r[1]:#x} r2={r[2]:#x} r3={r[3]:#x} lr={r[14]:#x}")
    if pc == 0x8011CEB8 and r[2] >= 0x80000000:
        raw = read_mem(r[2], 48)
        z = raw.find(b"\x00")
        print(f"      name: {raw[:z if z >= 0 else len(raw)]!r}")
    if pc == 0x80133B0C:
        raw = read_mem(r[0], 64)
        z = raw.find(b"\x00")
        print(f"      panic reason: {raw[:z if z >= 0 else len(raw)]!r}")
        break
    s.sendall(packet(b"c"))

s.sendall(packet(b"D"))
time.sleep(0.3)
s.close()
print("done, hits:", hits)
