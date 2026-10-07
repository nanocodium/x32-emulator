for name in ("mixdsp_image_48k_2", "fxdsp_image_48k_2"):
    d = open(rf"D:\x32\analysis\decrypted_413\binary\{name}", "rb").read()
    base = len(d) - 0x600
    print(name)
    for i in range(0x100):
        v = int.from_bytes(d[base + i * 6: base + i * 6 + 6], "little")
        if v and v != 0x073e00000000:
            print(f"   {0x90000 + i:06x} (vec {i // 4:2d}, slot {i % 4}): {v:012x}")
