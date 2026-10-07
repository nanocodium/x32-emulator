#!/usr/bin/env python3
"""Minimal QEMU HMP client over TCP: send commands, print responses."""
import socket
import sys
import time

port = int(sys.argv[1]) if len(sys.argv) > 1 else 4555
commands = sys.argv[2:]

for attempt in range(40):
    try:
        conn = socket.create_connection(("127.0.0.1", port), timeout=2)
        break
    except OSError:
        time.sleep(0.5)
else:
    print("connect failed")
    sys.exit(1)

conn.settimeout(2)


def drain(seconds=0.5):
    end = time.time() + seconds
    out = b""
    while time.time() < end:
        try:
            chunk = conn.recv(4096)
            if not chunk:
                break
            out += chunk
        except socket.timeout:
            pass
        except OSError:
            break
    return out.decode(errors="replace")


time.sleep(0.3)
drain(0.3)
for c in commands:
    conn.sendall((c + "\r\n").encode())
    time.sleep(0.4)
    text = drain(0.6)
    print(f"--- {c} ---")
    print(text[-2000:])
conn.close()
