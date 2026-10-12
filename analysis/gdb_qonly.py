#!/usr/bin/env python3
"""Single GDB ? + read; caller checks HMP status before/after."""
import socket
import time

s = socket.create_connection(("127.0.0.1", 1234), timeout=5)
s.settimeout(8)

def packet(p: bytes) -> bytes:
    return b"$" + p + b"#" + (b"%02x" % (sum(p) & 0xFF))

s.sendall(packet(b"?"))
time.sleep(1.0)
try:
    d = s.recv(65536)
    print("q-reply: %r" % d[:80], flush=True)
    try:
        s.sendall(b"+")
    except OSError:
        pass
except socket.timeout:
    print("q-reply: TIMEOUT (target running)", flush=True)
s.close()
print("closed", flush=True)
