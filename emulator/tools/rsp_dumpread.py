#!/usr/bin/env python3
"""Break at 0x8011d060 (md5_update of file data), dump r1 buffer to a file."""
import socket
import struct
import sys
import time

DUMP = sys.argv[1] if len(sys.argv) > 1 else "/mnt/d/x32/emulator/run4/fwread.bin"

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
print("bp:", cmd(b"Z0,8011d060,4"))

s.sendall(packet(b"c"))
print(">> continue")

deadline = time.time() + 50
hits = 0
saved = 0
while time.time() < deadline and hits < 6:
    out = recv_reply(0.2)
    if not out or (b"T05" not in out and b"S05" not in out):
        continue
    hits += 1
    r = getregs()
    if not r:
        continue
    pc = r[15]
    print(f"[{hits}] PC={pc:#010x} r0={r[0]:#010x} r1={r[1]:#010x} r2={r[2]:#010x} r11={r[11]:#010x}")
    if pc == 0x8011D060 and r[2] == 0x200 and 0x80000000 <= r[1] < 0x80400000:
        data = read_mem(r[1], 0x200)
        if len(data) == 0x200:
            fn = DUMP.replace(".bin", f"_{saved}.bin")
            open(fn, "wb").write(data)
            print(f"      dumped 512 bytes -> {fn}")
            saved += 1
    s.sendall(packet(b"c"))

s.sendall(packet(b"D"))
time.sleep(0.3)
s.close()
print("done, hits:", hits, "dumps:", saved)
