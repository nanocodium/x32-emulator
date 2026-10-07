import struct
import re

img = open(r"D:\x32\emulator\run4\ram.bin", "rb").read()
print("len", len(img))

pat = struct.pack("<I", 0x8015EF38)
idxs = [m.start() for m in re.finditer(re.escape(pat), img)]
print("vtable 0x8015EF38 file offsets:", [hex(i) for i in idxs[:20]])

print("wp8.log:")
try:
    print(open(r"D:\x32\emulator\run4\wp8.log", "rb").read())
except FileNotFoundError:
    print("missing")

print("qemu_s.out:")
try:
    print(open(r"D:\x32\emulator\run4\qemu_s.out", "rb").read())
except FileNotFoundError:
    print("missing")
