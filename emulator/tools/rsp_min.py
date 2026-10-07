#!/usr/bin/env python3
import socket
import sys
import time

port = int(sys.argv[1]) if len(sys.argv) > 1 else 1234
for _ in range(60):
    try:
        s = socket.create_connection(("127.0.0.1", port), timeout=2)
        break
    except OSError:
        time.sleep(0.5)
else:
    print("no connect")
    sys.exit(1)

s.settimeout(6)
time.sleep(1)
print("--- sending '?' ---")
s.sendall(b"$?#3f")
time.sleep(4)
try:
    data = s.recv(4096)
    print("reply:", data)
except Exception as e:
    print("no reply:", e)
s.close()
