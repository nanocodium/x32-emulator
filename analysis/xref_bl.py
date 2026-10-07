import struct
import sys

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

targets = {
    0x80135AB8: "send_bytes",
    0x80135BC8: "setup_B",
    0x80135DC0: "transfer_multiword",
    0x80135B0C: "unknown",
    0x80135D08: "mid_function",
}

hits = {t: [] for t in targets}
for off in range(0, len(img) - 4, 4):
    w = struct.unpack_from("<I", img, off)[0]
    if (w >> 28) == 0xE and (w & 0x0F000000) == 0x0B000000:  # BL
        imm = w & 0xFFFFFF
        if imm & 0x800000:
            imm -= 0x1000000
        tgt = base + off + 8 + imm * 4
        if tgt in hits:
            hits[tgt].append(base + off)

for t, name in targets.items():
    callers = hits[t]
    print(f"{name} {t:#x}: {len(callers)} callers")
    for c in callers[:12]:
        print(f"   {c:#010x}")
