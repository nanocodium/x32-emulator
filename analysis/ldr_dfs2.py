import struct

VALID = set(range(0x1B))
ZERO = {0x01, 0x02, 0x03, 0x07, 0x08, 0x09, 0x0A, 0x0F, 0x11, 0x17, 0x18, 0x19, 0x1A}
INIT = {0x04, 0x05, 0x06, 0x0B, 0x0C, 0x0D, 0x0E, 0x10, 0x12, 0x13, 0x14, 0x15, 0x16}
NAMES = {
    0x00: "FINAL_INIT", 0x01: "ZERO_DM16", 0x02: "ZERO_DM32", 0x03: "ZERO_DM40",
    0x04: "INIT_DM16", 0x05: "INIT_DM32", 0x06: "INIT_DM40", 0x07: "ZERO_PM16",
    0x08: "ZERO_PM32", 0x09: "ZERO_PM40", 0x0A: "ZERO_PM48", 0x0B: "INIT_PM16",
    0x0C: "INIT_PM32", 0x0D: "INIT_PM40", 0x0E: "INIT_PM48", 0x0F: "ZERO_DM64",
    0x10: "INIT_DM64", 0x11: "ZERO_PM64", 0x12: "INIT_PM64", 0x13: "INIT_PM8_EXT",
    0x14: "INIT_PM16_EXT", 0x15: "INIT_PM32_EXT", 0x16: "INIT_PM48_EXT",
    0x17: "ZERO_PM8_EXT", 0x18: "ZERO_PM16_EXT", 0x19: "ZERO_PM32_EXT",
    0x1A: "ZERO_PM48_EXT",
}


def search(path, start=0x600):
    d = open(path, "rb").read()
    n = len(d)
    memo = {}

    def zero_ok(pos, size):
        return pos + size <= n and all(b == 0 for b in d[pos:pos + size])

    def next_positions(pos):
        # 4-byte alignment, then optional zero-word skips
        cands = []
        p = pos
        while p % 4 and p < n:
            p += 1
        cands.append(p)
        for extra in (4, 6, 8, 12):
            q = p + extra
            while q % 4 and q < n:
                q += 1
            if zero_ok(p, extra):
                cands.append(q)
        return sorted(set(cands))

    def rec(pos, depth):
        if pos == n:
            return []
        if pos > n or depth > 80:
            return None
        if pos in memo:
            return memo[pos]
        if pos + 12 > n:
            memo[pos] = None
            return None
        tag, count, addr = struct.unpack_from("<3I", d, pos)
        if tag not in VALID:
            memo[pos] = None
            return None

        tails = []
        if tag == 0:
            tails = next_positions(pos + 12 + 6)
        elif tag in ZERO:
            tails = next_positions(pos + 12)
        else:
            for unit in (2, 4, 5, 6, 8):
                size = (count * unit + 11) // 12 * 12
                tails += next_positions(pos + 12 + size)
            tails = sorted(set(tails))

        for t in tails:
            r = rec(t, depth + 1)
            if r is not None:
                res = [(pos, tag, count, addr)] + r
                memo[pos] = res
                return res
        memo[pos] = None
        return None

    return d, rec(start, 0)


for name in ("mixdsp_image_48k_2", "fxdsp_image_48k_2"):
    path = rf"D:\x32\analysis\decrypted_413\binary\{name}"
    d, res = search(path)
    print(f"=== {name} ({len(d)} bytes)")
    if not res:
        print("  no parse found")
        continue
    for pos, tag, count, addr in res:
        print(f"   @{pos:#06x} {NAMES.get(tag, '?'):14s} count={count:<7} addr={addr:#010x}")
