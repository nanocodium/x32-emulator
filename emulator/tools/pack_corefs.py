import hashlib
import os
import struct
import sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = r"D:\x32\analysis\decrypted_413"
REV = b"4.13-0-g2e3bea4e"
SEED = b" - designed by Thomas Zint - "
MD5S = b"DCP bootloader"
BLOCK = 512

members = []
for dirpath, _, files in os.walk(os.path.join(ROOT, "binary")):
    for fn in sorted(files):
        full = os.path.join(dirpath, fn)
        rel = os.path.relpath(full, ROOT).replace("\\", "/")
        members.append((rel, full))
members.sort()

nfiles = len(members)
table_size = 128 + nfiles * 128
start_block = (table_size + BLOCK - 1) // BLOCK

directory = bytearray()
block = start_block
payload = bytearray()
for name, path in members:
    data = open(path, "rb").read()
    size = len(data)
    md5a = hashlib.md5(data[:512].ljust(512, b"\x00")).digest()
    md5b = hashlib.md5(data).digest()
    directory += name.encode()[:87].ljust(88, b"\x00")
    directory += struct.pack("<II", block, size)
    directory += md5a + md5b
    payload += data
    payload += b"\x00" * ((-size) % BLOCK)
    block += (size + BLOCK - 1) // BLOCK

rev88 = REV[:87].ljust(87, b"\x00") + b"\x00"
hdr = struct.pack("<II", nfiles, block)

dir_full = bytearray(rev88 + hdr + b"\x00" * 32 + directory)
while len(dir_full) % BLOCK:
    dir_full += b"\x00"

# dir md5: computed with [96:112]=0 and [112:128]=md5("DCP bootloader")
d = bytearray(dir_full)
d[96:112] = b"\x00" * 16
d[112:128] = hashlib.md5(MD5S).digest()
dir_md5 = hashlib.md5(bytes(d)).digest()

image = bytearray(rev88 + hdr + b"\x00" * 16 + dir_md5 + directory)
while len(image) % BLOCK:
    image += b"\x00"
image += payload

if len(image) != block * BLOCK:
    print(f"WARNING size mismatch: {len(image)} != {block*BLOCK}")

body = bytearray(image)
body[96:112] = b"\x00" * 16
image[96:112] = hashlib.md5(SEED + bytes(body)).digest()

out = r"D:\x32\emulator\run\corefs_plain.update"
open(out, "wb").write(image)
print(f"wrote {out} size={len(image)} members={nfiles} blocks={block}")
print("names:", [m[0] for m in members])
