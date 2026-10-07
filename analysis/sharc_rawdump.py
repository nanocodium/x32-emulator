d = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()

for start in (0x60C, 0x1000, 0x1F00):
    print(f"raw bytes at 0x{start:x}:")
    for row in range(4):
        off = start + row * 16
        print(f"  {off:06x}: " + " ".join(f"{b:02x}" for b in d[off:off + 16]))
    print()
