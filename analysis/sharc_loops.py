mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()
PERM = (4, 2, 3, 1, 0, 5)

back = 0
total = 0
for i in range(1937):
    b = [mix[0x60C + i * 6 + p] for p in PERM]
    v = int.from_bytes(bytes(b), "little")
    if (v >> 40) & 0x1F == 0x0C:  # T12a do-until counter expired
        rel = v & 0xFFFFFF
        if rel & 0x800000:
            rel -= 0x1000000
        total += 1
        tgt = 0x90100 + i + rel
        ok = 0x90100 <= tgt < 0x90100 + 1938
        if rel < 0 and ok:
            back += 1
        else:
            print(f"  T12a @{0x90100 + i:06x} rel={rel:+#x} tgt={tgt:06x}"
                  f" {'in-range' if ok else 'OUT'}")
print(f"T12a loops: {back}/{total} backward & in-range")

# check the odd first section word (padding) is zero
print("last unit of section1:", mix[0x60C + 1937 * 6:0x60C + 1938 * 6].hex())
