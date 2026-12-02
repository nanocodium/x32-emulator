#!/usr/bin/env python3
"""TCP -> X32 OSC (UDP) bridge. Runs inside WSL.

Listens on TCP 0.0.0.0:10024 (reachable from Windows via WSL2 localhost
mirror, where raw UDP/10023 is not). Protocol per request:
    client -> server: uint32 BE length N, then N bytes of one OSC datagram
    server -> client: uint32 BE length M, then M bytes of the first UDP
                      reply datagram, or 0xFFFFFFFF if no reply in time.
Each TCP connection may carry many sequential requests. Threaded.
Usage: python3 osc_bridge.py [tcp_port [osc_host [osc_port]]]
"""
import socket
import struct
import sys
import threading

TCP_PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 10024
OSC_HOST = sys.argv[2] if len(sys.argv) > 2 else "127.0.0.1"
OSC_PORT = int(sys.argv[3]) if len(sys.argv) > 3 else 10023


def recvall(c, n):
    buf = b""
    while len(buf) < n:
        d = c.recv(n - len(buf))
        if not d:
            return None
        buf += d
    return buf


def handle(conn, addr):
    u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    u.bind(("0.0.0.0", 0))
    u.settimeout(1.5)
    try:
        while True:
            hdr = recvall(conn, 4)
            if hdr is None:
                return
            (n,) = struct.unpack(">I", hdr)
            if n > 65507 or n < 4:
                return
            data = recvall(conn, n)
            if data is None:
                return
            try:
                u.sendto(data, (OSC_HOST, OSC_PORT))
            except OSError:
                conn.sendall(struct.pack(">I", 0xFFFFFFFF))
                continue
            try:
                reply, _ = u.recvfrom(8192)
                conn.sendall(struct.pack(">I", len(reply)) + reply)
            except socket.timeout:
                conn.sendall(struct.pack(">I", 0xFFFFFFFF))
            except OSError:
                return
    finally:
        try:
            conn.close()
        except OSError:
            pass
        u.close()


srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("0.0.0.0", TCP_PORT))
srv.listen(16)
print("osc_bridge: TCP :%d -> OSC %s:%d" % (TCP_PORT, OSC_HOST, OSC_PORT),
      flush=True)
while True:
    c, a = srv.accept()
    threading.Thread(target=handle, args=(c, a), daemon=True).start()
