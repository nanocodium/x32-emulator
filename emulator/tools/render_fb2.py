#!/usr/bin/env python3
"""Render more pixel-format variants of the framebuffer dump."""
import struct
import sys
import zlib

src = sys.argv[1] if len(sys.argv) > 1 else "fb_f.bin"
data = open(src, "rb").read()
W, H = 800, 480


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


# 24bpp RGB and BGR
if len(data) >= W * H * 3:
    rgb = bytearray()
    bgr = bytearray()
    for i in range(W * H):
        r, g, b = data[i * 3], data[i * 3 + 1], data[i * 3 + 2]
        rgb += bytes((r, g, b))
        bgr += bytes((b, g, r))
    write_png(src + ".rgb888.png", rgb)
    write_png(src + ".bgr888.png", bgr)

# 32bpp XRGB / BGRA
if len(data) >= W * H * 4:
    px = bytearray()
    for i in range(W * H):
        b, g, r = data[i * 4], data[i * 4 + 1], data[i * 4 + 2]
        px += bytes((r, g, b))
    write_png(src + ".xrgb8888.png", px)
