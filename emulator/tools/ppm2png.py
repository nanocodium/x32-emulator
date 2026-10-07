import struct
import sys
import zlib

src = sys.argv[1]
dst = sys.argv[2]
raw = open(src, "rb").read()

# parse P6
parts = raw.split(b"\n", 3)
assert parts[0] == b"P6", parts[0]
w, h = map(int, parts[1].split())
maxv = int(parts[2])
pix = parts[3]
assert maxv == 255 and len(pix) == w * h * 3, (len(pix), w * h * 3)


def chunk(typ, payload):
    c = struct.pack(">I", len(payload)) + typ + payload
    return c + struct.pack(">I", zlib.crc32(typ + payload) & 0xFFFFFFFF)


scan = b"".join(b"\x00" + pix[y * w * 3:(y + 1) * w * 3] for y in range(h))
png = b"\x89PNG\r\n\x1a\n"
png += chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
png += chunk(b"IDAT", zlib.compress(scan, 6))
png += chunk(b"IEND", b"")
open(dst, "wb").write(png)
print(f"{src}: {w}x{h} -> {dst}")
