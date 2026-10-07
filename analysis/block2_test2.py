import struct, hashlib, sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

MASK = 0xFFFFFFFF
SEED = b" - designed by Thomas Zint - "

def u32(x): return x & MASK

def xtea_dec_block(v0, v1, k, rounds, delta, total_start):
    total = u32(total_start)
    for _ in range(rounds):
        v1 = u32(v1 - ((u32(((v0 << 4) ^ (v0 >> 5)) + v0) ^ u32(total + k[(total >> 11) & 3]))))
        total = u32(total - delta)
        v0 = u32(v0 - ((u32(((v1 << 4) ^ (v1 >> 5)) + v1) ^ u32(total + k[total & 3]))))
    return v0, v1

def plausible_bmp(pt):
    if len(pt) < 18:
        return False
    if pt[0:2] != b"BM" or pt[6:10] != b"\x00\x00\x00\x00":
        return False
    offbits = struct.unpack_from("<I", pt, 10)[0]
    dibsize = struct.unpack_from("<I", pt, 14)[0]
    return offbits in (26, 54, 118, 122, 138, 14) and dibsize in (12, 40, 64, 108, 124)

def main():
    img = open(r"D:\x32\firmware\X32_Firmware_4.13.update", "rb").read()
    n = struct.unpack_from("<I", img, 88)[0]
    rev = img[0:88].split(b"\x00")[0]
    block = size = None
    for i in range(n):
        off = 128 + i*128
        name = img[off:off+88].split(b"\x00")[0].decode()
        b, s = struct.unpack_from("<II", img, off+88)
        if name == "logo/X32.bmp":
            block, size = b, s
    data = img[block*512:block*512+size]
    base = hashlib.md5(rev + b"logo/X32.bmp" + SEED).digest()
    kb = list(struct.unpack("<IIII", base))
    nameb = b"logo/X32.bmp"
    R = 4
    DELTA = 0x9E3779B9

    def ecb_block(c0, c1, k):
        return xtea_dec_block(c0, c1, k, R, DELTA, u32(DELTA * R))

    c1b = struct.unpack_from("<II", data, 0)
    c2b = struct.unpack_from("<II", data, 8)
    c3b = struct.unpack_from("<II", data, 16)

    hits = 0

    def report(tag):
        nonlocal hits
        hits += 1
        print("HIT", tag)

    # 1) MD5 key schedule: key_j = md5(base + variants of counter)
    for j in range(0, 4):
        counter_variants = {
            "u32j": struct.pack("<I", j),
            "u32j1": struct.pack("<I", j + 1),
            "ascii": str(j).encode(),
            "u64": struct.pack("<Q", j),
            "u32abs": struct.pack("<I", block + j),
        }
        for cvn, cv in counter_variants.items():
            for tag, buf in (("K+c", base + cv), ("c+K", cv + base), ("K+c+name", base + cv + nameb), ("name+c+K", nameb + cv + base)):
                k = list(struct.unpack("<IIII", hashlib.md5(buf).digest()))
                d0, d1 = ecb_block(c2b[0], c2b[1], k)
                pt = struct.pack("<II", d0, d1)
                if plausible_bmp(b"BM" + struct.pack("<I", size) + b"\x00\x00\x00\x00" + pt):
                    report(f"md5sched j={j} {cvn} {tag} {pt.hex()}")

    # 2) carry-sum variants
    for carry_dir in ("desc", "asc"):
        total = u32(DELTA * R) if carry_dir == "asc" else u32(DELTA * R * 2)
        # block1
        d0, d1 = xtea_dec_block(*c1b, kb, R, DELTA, total)
        total = u32(total + DELTA * R) if carry_dir == "asc" else u32(total - DELTA * R)
        d2, d3 = xtea_dec_block(*c2b, kb, R, DELTA, total)
        if plausible_bmp(b"BM" + struct.pack("<I", size) + b"\x00\x00\x00\x00" + struct.pack("<II", d2, d3)):
            report(f"carry {carry_dir}")

    # 3) rotate/permute key schedules per block
    import itertools
    perms = list(itertools.permutations(range(4)))
    for pi, perm in enumerate(perms):
        k = [kb[perm[0]], kb[perm[1]], kb[perm[2]], kb[perm[3]]]
        d0, d1 = ecb_block(c2b[0], c2b[1], k)
        if plausible_bmp(b"BM" + struct.pack("<I", size) + b"\x00\x00\x00\x00" + struct.pack("<II", d0, d1)):
            report(f"perm {perm}")

    # 4) key word rotate by +step
    for rot in range(1, 4):
        k = kb[rot:] + kb[:rot]
        d0, d1 = ecb_block(c2b[0], c2b[1], k)
        if plausible_bmp(b"BM" + struct.pack("<I", size) + b"\x00\x00\x00\x00" + struct.pack("<II", d0, d1)):
            report(f"rot {rot}")

    # 5) WING-style advance with expanded step candidates
    steps = {}
    for v in range(0, 4096):
        steps[f"v{v}"] = v
    for v in (block, size, size//512, block*512, block+ (size+511)//512, 0xFEEDCAFE, 0x9E3779B9, 0x37B99E79, 0xC8466187):
        steps[f"x{v:x}"] = v
    for sname, step in steps.items():
        k = list(kb)
        k[0] = u32(k[0] + ((step >> 24) & 0xFF))
        k[1] = u32(k[1] + ((step >> 16) & 0xFF))
        k[2] = u32(k[2] + ((step >> 8) & 0xFF))
        k[3] = u32(k[3] + (step & 0xFF))
        d0, d1 = ecb_block(c2b[0], c2b[1], k)
        if plausible_bmp(b"BM" + struct.pack("<I", size) + b"\x00\x00\x00\x00" + struct.pack("<II", d0, d1)):
            report(f"advance step={sname} {step}")

    # 6) additive step to single word / all words
    for sname, step in [("blk", block), ("size", size), ("one", 1), ("delta", DELTA)]:
        for widx in range(4):
            k = list(kb)
            k[widx] = u32(k[widx] + step)
            d0, d1 = ecb_block(c2b[0], c2b[1], k)
            if plausible_bmp(b"BM" + struct.pack("<I", size) + b"\x00\x00\x00\x00" + struct.pack("<II", d0, d1)):
                report(f"addw step={sname} idx={widx}")
        k = [u32(x + step) for x in kb]
        d0, d1 = ecb_block(c2b[0], c2b[1], k)
        if plausible_bmp(b"BM" + struct.pack("<I", size) + b"\x00\x00\x00\x00" + struct.pack("<II", d0, d1)):
            report(f"addall step={sname}")

    print("done hits", hits)

if __name__ == "__main__":
    main()
