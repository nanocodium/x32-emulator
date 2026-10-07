#!/usr/bin/env python3
"""Send an OSC /xinfo probe to the emulated X32 via QEMU user-net hostfwd."""
import socket
import sys
import time

host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 10023

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0))
s.settimeout(5)

for probe in (b"/xinfo\x00\x00\x00,\x00\x00\x00", b"/info\x00\x00\x00,\x00\x00\x00"):
    print(f"-> {probe!r}")
    s.sendto(probe, (host, port))
    try:
        data, addr = s.recvfrom(4096)
        print(f"<- from {addr}: {data[:160]!r}")
    except socket.timeout:
        print("   (no reply)")
    time.sleep(1)
s.close()
