mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2",
           "rb").read()
PERM = (0, 1, 3, 2, 4, 5)
n = 0
for i in range(1937):
    w = mix[0x60C + i * 6: 0x60C + i * 6 + 6]
    v = int.from_bytes(bytes(w[p] for p in PERM), "little")
    if (v >> 45) & 7 != 1:
        continue
    cu = (v >> 20) & 7
    op = (v >> 12) & 0xFF
    if cu == 0 and op == 0x80:
        n += 1
        print(f"@{0x90100 + i:06x} word={v:012x} b=["
              f"{' '.join(f'{b:02x}' for b in w)}]")
        # hypothesis B: compute = bits 23-0, CU = 23-21
        cuB = (v >> 21) & 7
        opB = (v >> 13) & 0xFF
        rnB = (v >> 9) & 0xF
        rxB = (v >> 5) & 0xF
        ryB = (v >> 1) & 0xF
        print(f"   A: CU={cu} op=0x{op:02x}")
        print(f"   B: CU={cuB} op=0x{opB:02x} rn={rnB} rx={rxB} ry={ryB}")
        if n >= 6:
            break
print("found", n)
