#!/usr/bin/env python3
"""Verbose QEMU gdbstub probe: use '?' and Ctrl-C to get a stop reply."""
import socket
import sys
import time

port = 1235

for _ in range(60):
    try:
        s = socket.create_connection(("127.0.0.1", port), timeout=2)
        break
    except OSError:
        time.sleep(0.5)
else:
    print("no connect")
    sys.exit(1)
s.settimeout(0.5)
buf = b""


def pump(seconds, label):
    global buf
    end = time.time() + seconds
    while time.time() < end:
        try:
            c = s.recv(4096)
            if not c:
                print(f"[{label}] closed")
                return
            buf += c
        except socket.timeout:
            continue
        except OSError as e:
            print(f"[{label}] err {e}")
            return
    print(f"[{label}] raw: {buf!r}")
    buf = b""


def send(pkt):
    s.sendall(b"$" + pkt + b"#" + bytes([sum(pkt) & 0xFF]))
    print(f"[sent] {pkt!r}")


pump(1.0, "connect")
s.sendall(b"\x03")   # break / interrupt
print("[sent] <break>")
pump(2.0, "after break")
send(b"?")
pump(2.0, "after ?")
if not buf:
    send(b"qSupported:multiprocess+;swbreak+;hwbreak+")
    pump(2.0, "after qSupported")
send(b"g")
pump(2.0, "after g")
send(b"D")
pump(0.5, "detach")
s.close()
print("probe done")
