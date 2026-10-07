import struct, sys

# Scan dcpapp for ARM "LDR Rd, [pc, #imm]" instructions targeting specific literals,
# to find the code that reads/writes the config global at 0x8016C554.
img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

def va(off): return base + off
def off_of(x): return x - base

targets = {}
for va_t in [base+0x108B0, base+0x118F8, base+0x11A68, base+0x11B60, base+0x11D30]:
    targets[va_t] = []

for off in range(0, len(img) - 4, 4):
    w = struct.unpack_from("<I", img, off)[0]
    # LDR (immediate, literal): cond=1110, 01 I=0 P=1 U=1 B=0 W=0 L=1, Rn=1111
    if (w >> 28) == 0xE and (w & 0x0FF00000) == 0x05900000 and (w & 0x000F0000) == 0x000F0000:
        imm = w & 0xFFF
        rd = (w >> 12) & 0xF
        tgt = va(off) + 8 + imm
        if tgt in targets:
            targets[tgt].append((va(off), rd, off))

for t, hits in targets.items():
    print(f"literal {t:#x}: {len(hits)} ldr code sites")
    for a, rd, off in hits[:12]:
        print(f"   ldr r{rd}, [pc] at {a:#x} (file 0x{off:x})")
