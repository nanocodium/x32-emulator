import struct
import sys

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

targets = {}
for a in sys.argv[1:]:
    targets[int(a, 16)] = True

hits = {t: [] for t in targets}
for off in range(0, len(img) - 4, 4):
    w = struct.unpack_from("<I", img, off)[0]
    if (w & 0x0F000000) == 0x0B000000 and (w >> 28) in (0xE, 0xF):  # BL / BLX
        imm = w & 0xFFFFFF
        if imm & 0x800000:
            imm -= 0x1000000
        tgt = base + off + 8 + imm * 4
        if tgt in hits:
            hits[tgt].append(base + off)

for t in targets:
    callers = hits[t]
    print(f"target {t:#010x}: {len(callers)} callers")
    for c in callers[:20]:
        print(f"   call at {c:#010x}")
