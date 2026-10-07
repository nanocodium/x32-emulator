#!/usr/bin/env python3
"""Render framebuffer with explicit stride/format.

Usage: render_fb3.py <file> <stride_bytes> <width> <height> <bpp:16|24|8>
"""
import struct
import sys
import zlib

src, stride, W, H, bpp = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
data = open(src, "rb").read()


def write_png(path, pixels):
    def chunk(typ, payload):
        c = struct.pack(">I", len(payload)) + typ + payload
        return c + struct.pack(">I", zlib.crc32(typ + payload) & 0xFFFFFFFF)

    raw = b"".join(b"\x00" + pixels[y * W * 3:(y + 1) * W * 3] for y in range(H))
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 6))
    png += chunk(b"IEND", b"")
    open(path, "wb").write(png)
    print("wrote", path)


px = bytearray()
for y in range(H):
    row = y * stride
    if row + W * (bpp // 8) > len(data):
        px += b"\x00" * W * 3
        continue
    for x in range(W):
        o = row + x * (bpp // 8)
        if bpp == 16:
            v = data[o] | (data[o + 1] << 8)
            px += bytes((((v >> 11) & 0x1F) << 3, ((v >> 5) & 0x3F) << 2, (v & 0x1F) << 3))
        elif bpp == 24:
            px += bytes((data[o + 2], data[o + 1], data[o]))
        else:
            g = data[o]
            px += bytes((g, g, g))
write_png(f"{src}.s{stride}.w{W}.h{H}.b{bpp}.png", px)
