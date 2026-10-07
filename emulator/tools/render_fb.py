#!/usr/bin/env python3
"""Analyze and render a candidate framebuffer dump as PNG (no PIL required)."""
import struct
import sys
import zlib

src = sys.argv[1] if len(sys.argv) > 1 else "fb_f.bin"
data = open(src, "rb").read()

last = max((i for i, b in enumerate(data) if b), default=-1)
print(f"size={len(data)} last_nonzero={last:#x} ({last + 1} bytes)")
print(f"as 800x480x2 = {800 * 480 * 2} bytes, as 800x480x4 = {800 * 480 * 4} bytes")


def write_png(path, pixels, w, h):
    def chunk(typ, payload):
        c = struct.pack(">I", len(payload)) + typ + payload
        return c + struct.pack(">I", zlib.crc32(typ + payload) & 0xFFFFFFFF)

    raw = b"".join(b"\x00" + pixels[y * w * 3:(y + 1) * w * 3] for y in range(h))
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 6))
    png += chunk(b"IEND", b"")
    open(path, "wb").write(png)
    print("wrote", path)


W, H = 800, 480
if len(data) >= W * H * 2:
    px565 = bytearray()
    for y in range(H):
        row = data[y * W * 2:(y + 1) * W * 2]
        for x in range(W):
            v = row[x * 2] | (row[x * 2 + 1] << 8)
            r = ((v >> 11) & 0x1F) << 3
            g = ((v >> 5) & 0x3F) << 2
            b = (v & 0x1F) << 3
            px565 += bytes((r, g, b))
    write_png(src + ".rgb565le.png", px565, W, H)

    px565be = bytearray()
    for y in range(H):
        row = data[y * W * 2:(y + 1) * W * 2]
        for x in range(W):
            v = (row[x * 2] << 8) | row[x * 2 + 1]
            r = ((v >> 11) & 0x1F) << 3
            g = ((v >> 5) & 0x3F) << 2
            b = (v & 0x1F) << 3
            px565be += bytes((r, g, b))
    write_png(src + ".rgb565be.png", px565be, W, H)
