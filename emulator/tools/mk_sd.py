import struct, sys

# Build an MBR-partitioned SD image mimicking the documented X32 layout:
#   p1 bootloader 4MB, p2 app 72MB, p3 library 40MB, p4 settings 4MB
# (all with 1MB alignment). Content is zero for the first probe.

def build(path, total_mb=128, parts=None):
    if parts is None:
        parts = [
            # (type, start_lba, sectors)
            (0x0B, 2048, 8192),        # 4 MB
            (0x0B, 2048 + 8192 + 2048, 147456),   # ~72 MB
            (0x0B, 2048 + 8192 + 2048 + 147456 + 2048, 81920),  # ~40 MB
            (0x0B, 2048 + 8192 + 2048 + 147456 + 2048 + 81920 + 2048, 8192),  # 4 MB
        ]
    total = total_mb * 1024 * 1024
    img = bytearray(total)
    # MBR signature
    img[510] = 0x55
    img[511] = 0xAA
    for i, (ptype, start, sectors) in enumerate(parts[:4]):
        off = 0x1BE + i * 16
        img[off + 0] = 0x00                # not bootable
        img[off + 1:off + 4] = bytes([0, 0, 0])  # CHS start (unused)
        img[off + 4] = ptype
        img[off + 5:off + 8] = bytes([0, 0, 0])
        struct.pack_into("<I", img, off + 8, start)
        struct.pack_into("<I", img, off + 12, sectors)
    with open(path, "wb") as f:
        f.write(img)
    print(f"wrote {path} ({total} bytes), partitions: {[(hex(t), s, n) for t, s, n in parts]}")

if __name__ == "__main__":
    build(sys.argv[1] if len(sys.argv) > 1 else "sd.img")
