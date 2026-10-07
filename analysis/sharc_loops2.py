mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()
PERM = (4, 2, 3, 1, 0, 5)

back = total = 0
for i in range(1937):
    b = [mix[0x60C + i * 6 + p] for p in PERM]
    v = int.from_bytes(bytes(b), "little")
    if (v >> 40) & 0x1F == 0x0C:
        total += 1
        rel = v & 0xFFFF
        if rel & 0x8000:
            rel -= 0x10000
        cnt = (v >> 16) & 0xFF
        for conv, tgt in (("ia+rel", 0x90100 + i + rel),
                          ("ia+1+rel", 0x90100 + i + 1 + rel)):
            if 0x90100 <= tgt < 0x90100 + 1938:
                back += 1
                print(f"  {0x90100 + i:06x}: cnt={cnt} rel={rel} tgt={tgt:06x}"
                      f" ({conv})")
                break
        else:
            print(f"  {0x90100 + i:06x}: cnt={cnt} rel={rel} OUT")
print(f"T12a loops in range: {back}/{total}")
