#!/usr/bin/env python3
"""Query QEMU HMP help and try pmemsave variants."""
import socket
import sys
import time

port = 4555
for attempt in range(40):
    try:
        conn = socket.create_connection(("127.0.0.1", port), timeout=2)
        break
    except OSError:
        time.sleep(0.5)
else:
    sys.exit(1)
conn.settimeout(1)


def send(cmd, wait=0.6):
    try:
        conn.sendall((cmd + "\r\n").encode())
        time.sleep(wait)
        out = b""
        end = time.time() + 1.0
        while time.time() < end:
            try:
                c = conn.recv(8192)
                if not c:
                    break
                out += c
            except socket.timeout:
                pass
        print(out.decode(errors="replace"))
    except OSError as e:
        print("conn error:", e)


time.sleep(0.5)
send("")
send("help pmemsave")
send("pmemsave 0x80300000 0x400000 /tmp/ram.bin")
conn.close()
