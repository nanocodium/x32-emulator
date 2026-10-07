import struct

FILES = {
    "mix": r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2",
    "fx": r"D:\x32\analysis\decrypted_413\binary\fxdsp_image_48k_2",
}

# sanity ranges for a SHARC load address
def addr_ok(a):
    return (0x00080000 <= a <= 0x000FFFFF) or (0x04000000 <= a <= 0x04400000) or a == 0

def try_layout(d, h, u, t, verbose=False):
    pos = 0x600
    n = len(d)
    blocks = []
    guard = 0
    while pos + 12 <= n:
        guard += 1
        if guard > 500:
            return None
        tag, count, addr = struct.unpack_from("<3I", d, pos)
        if tag != 5 or count == 0 or count > 0x200000 or not addr_ok(addr):
            return None
        blocks.append((pos, count, addr))
        pos = pos + h + count * u + t
    if pos == n or (pos >= n and pos - n <= 3):
        return blocks
    return None

for name, path in FILES.items():
    d = open(path, "rb").read()
    print(f"=== {name} ({len(d)} bytes) ===")
    found = False
    for h in (12, 16, 20, 24, 28, 32):
        for u in (4, 6):
            for t in (0, 4, 8, 12, 16, 20, 24, 32):
                blocks = try_layout(d, h, u, t)
                if blocks:
                    print(f"  MATCH h={h} u={u} t={t}: {len(blocks)} blocks")
                    for pos, count, addr in blocks[:25]:
                        print(f"    @{pos:#06x} count={count:#x} addr={addr:#010x}")
                    if len(blocks) > 25:
                        print(f"    ... {len(blocks)-25} more")
                    found = True
                    break
            if found:
                break
        if found:
            break
    if not found:
        print("  no layout matched")
