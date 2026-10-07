#!/usr/bin/env python3
"""Minimal GDB RSP client: write memory into a running QEMU gdbstub.

Usage: rsp_write.py <addr_hex> <hexbytes> [port]
"""
import socket
import sys
import time


def send(conn, packet):
    data = b"$" + packet + b"#" + bytes([sum(packet) & 0xFF])
    conn.sendall(data)
    # wait for +
    while True:
        c = conn.recv(1)
        if not c:
            raise RuntimeError("closed")
        if c == b"+":
            break
        if c == b"$":  # server initiated packet, read until '#'
            while True:
                c = conn.recv(1)
                if not c:
                    raise RuntimeError("closed")
                if c == b"#":
                    conn.recv(2)
                    break


def main():
    addr = int(sys.argv[1], 16)
    payload = bytes.fromhex(sys.argv[2])
    port = int(sys.argv[3]) if len(sys.argv) > 3 else 1234

    for attempt in range(30):
        try:
            conn = socket.create_connection(("127.0.0.1", port), timeout=2)
            break
        except OSError:
            time.sleep(0.5)
    else:
        print("could not connect")
        return 1

    conn.settimeout(3)
    # flush any pending server packets
    try:
        conn.recv(4096)
    except Exception:
        pass

    pkt = ("M%x,%x:" % (addr, len(payload))).encode() + payload.hex().encode()
    send(conn, pkt)
    print(f"wrote {payload.hex()} at {addr:#x}")
    # detach (resumes the VM)
    send(conn, b"D")
    conn.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
