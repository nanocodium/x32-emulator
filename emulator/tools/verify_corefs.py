import hashlib
import struct

PART2 = 0x600000
img = open(r"D:\x32\emulator\run\sd_core.img", "rb").read()
base = PART2

sec0 = img[base:base + 512]
label = sec0[:sec0.index(b"\x00")].decode()
n = struct.unpack_from("<I", sec0, 0x58)[0]
m = struct.unpack_from("<I", sec0, 0x5C)[0]
disk_hash = sec0[0x70:0x80]
print(f"label={label!r} N={n} M={m} disk_hash={disk_hash.hex()}")

entries = []
for i in range(3):
    entries.append(sec0[0x80 + i * 128:0x80 + (i + 1) * 128])
sector_idx = 1
while len(entries) < n:
    s = img[base + sector_idx * 512:base + (sector_idx + 1) * 512]
    for i in range(4):
        if len(entries) >= n:
            break
        entries.append(s[i * 128:(i + 1) * 128])
    sector_idx += 1

dir_sectors = sector_idx
h = hashlib.md5()
for i in range(dir_sectors):
    s = bytearray(img[base + i * 512:base + (i + 1) * 512])
    if i == 0:
        s[0x70:0x80] = hashlib.md5(b"DCP bootloader").digest()
    h.update(s)
print("dir hash match:", h.digest() == disk_hash)

for idx, e in enumerate(entries):
    name = e[:e.index(b"\x00")].decode()
    if name == "prefs/sysprefs":
        start, size = struct.unpack_from("<II", e, 0x58)
        stored = e[0x60:0x70]
        data = img[base + start * 512:base + start * 512 + 512]
        calc = hashlib.md5(data).digest()
        print(f"found at entry {idx}: start={start} size={size}")
        print("  entry hash stored:", stored.hex())
        print("  entry hash calc  :", calc.hex(), "match:", stored == calc)
        real = img[base + start * 512:base + start * 512 + size]
        print("  first bytes:", real[:16])
        print("  full py hash of file:", hashlib.md5(img[base + start * 512:base + start * 512 + ((size + 511) // 512) * 512]).hexdigest())
        break
else:
    print("prefs/sysprefs not found")
