import struct, hashlib, itertools, sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

MASK = 0xFFFFFFFF
SEED = b" - designed by Thomas Zint - "
MD5STRING = b"DCP bootloader"

def u32(x):
    return x & MASK

def rolling_decrypt(buf, base_key, rounds, delta, step, advance="pair", swap=False):
    """WING-style rolling XTEA decrypt. buf: bytearray. base_key: 16 bytes. step: u32."""
    key = list(struct.unpack("<IIII", base_key))
    n = len(buf)
    offset = 0
    words_left = n // 4
    while words_left > 0:
        y = struct.unpack_from("<I", buf, offset)[0]
        z = struct.unpack_from("<I", buf, offset + 4)[0] if words_left > 1 else 0
        if rounds > 0:
            total = u32(delta * rounds + 0x2A)
            while True:
                if swap:
                    y = u32(y - ((u32(((z >> 5) ^ u32(z << 4)) + z) ^ u32(total + key[total & 3]))))
                    total = u32(total - delta)
                    z = u32(z - ((u32(((y >> 5) ^ u32(y << 4)) + y) ^ u32(total + key[(total >> 11) & 3]))))
                else:
                    z = u32(z - ((u32(((y >> 5) ^ u32(y << 4)) + y) ^ u32(total + key[(total >> 11) & 3]))))
                    total = u32(total - delta)
                    y = u32(y - ((u32(((z >> 5) ^ u32(z << 4)) + z) ^ u32(total + key[total & 3]))))
                if total == 0x2A:
                    break
        struct.pack_into("<I", buf, offset, y)
        offset += 4
        words_left -= 1
        if words_left > 0:
            struct.pack_into("<I", buf, offset, z)
            offset += 4
            words_left -= 1
        # advance key
        if advance == "pair":
            key[0] = u32(key[0] + ((step >> 24) & 0xFF))
            key[1] = u32(key[1] + ((step >> 16) & 0xFF))
            key[2] = u32(key[2] + ((step >> 8) & 0xFF))
            key[3] = u32(key[3] + (step & 0xFF))
        elif advance == "size":
            key[0] = u32(key[0] + (((step >> 24) & 0xFF) * 256))
            key[1] = u32(key[1] + (((step >> 16) & 0xFF) * 256))
            key[2] = u32(key[2] + (((step >> 8) & 0xFF) * 256))
            key[3] = u32(key[3] + ((step & 0xFF) * 256))
    return buf

def standard_xtea_decrypt(buf, key16, rounds=32, delta=0x9E3779B9):
    k = struct.unpack("<IIII", key16)
    for off in range(0, len(buf) - 7, 8):
        v0, v1 = struct.unpack_from("<II", buf, off)
        s = u32(delta * rounds)
        for _ in range(rounds):
            v1 = u32(v1 - ((u32(((v0 << 4) ^ (v0 >> 5)) + v0)) ^ u32(s + k[(s >> 11) & 3])))
            s = u32(s - delta)
            v0 = u32(v0 - ((u32(((v1 << 4) ^ (v1 >> 5)) + v1)) ^ u32(s + k[s & 3])))
        struct.pack_into("<II", buf, off, v0, v1)
    return buf

def key_md5(rev, name, seed=SEED):
    return hashlib.md5(rev + name + seed).digest()

def check_bmp(buf, size):
    if len(buf) < 18:
        return False
    if buf[0:2] != b"BM":
        return False
    bfsize = struct.unpack_from("<I", buf, 2)[0]
    offbits = struct.unpack_from("<I", buf, 10)[0]
    dibsize = struct.unpack_from("<I", buf, 14)[0]
    return bfsize == size and offbits in (54, 62, 118, 122, 138) and dibsize in (40, 108, 124)

def main():
    img = open(r"D:\x32\firmware\X32_Firmware_4.13.update", "rb").read()
    n = struct.unpack_from("<I", img, 88)[0]
    packsize = struct.unpack_from("<I", img, 92)[0]
    rev_hdr = img[0:88].split(b"\x00")[0]
    target = None
    for i in range(n):
        off = 128 + i*128
        name = img[off:off+88].split(b"\x00")[0].decode()
        block, size = struct.unpack_from("<II", img, off+88)
        if name == "logo/X32.bmp":
            target = (name, block, size, img[block*512:block*512+size])
    name, block, size, data = target
    print(f"target {name} block={block} size={size}")

    rev_variants = [
        ("hdr", rev_hdr),
        ("hdr87z", img[0:87]),
        ("dev", b"INTERNAL_DEVELOPMENT_VERSION_DO_NOT_DISTRIBUTE"),
    ]
    deltas = [0x37B99E79, 0x9E3779B9]
    roundss = [1, 2, 3, 4, 6, 8, 9, 12, 16, 24, 32, 48, 64]
    steps = {
        "blk": block, "size": size, "nfiles": n, "pack": packsize,
        "feed": 0xFEEDCAFE, "delta": 0x37B99E79, "std": 0x9E3779B9,
        "c846": 0xC8466187, "modf": block, "zero": 0,
    }
    advances = ["pair", "size"]
    found = []

    for rl, rev in rev_variants:
        for namekey in (name.encode(), name.split("/")[-1].encode()):
            key = key_md5(rev, namekey)
            # also try key = md5(md5string) mixed
            for delta in deltas:
                for r in roundss:
                    for sname, step in steps.items():
                        for adv in advances:
                            for swap in (False, True):
                                buf = bytearray(data[:64])
                                try:
                                    rolling_decrypt(buf, key, r, delta, step, adv, swap)
                                except Exception:
                                    continue
                                if check_bmp(bytes(buf), size):
                                    print(f"HIT rolling: rev={rl} name={namekey!r} delta=0x{delta:x} rounds={r} step={sname} adv={adv} swap={swap}")
                                    found.append(("rolling", rl, namekey, delta, r, sname, adv, swap))
            for delta in (0x9E3779B9, 0x37B99E79):
                for r in (16, 24, 32, 48, 64):
                    buf = bytearray(data[:64])
                    standard_xtea_decrypt(buf, key, r, delta)
                    if check_bmp(bytes(buf), size):
                        print(f"HIT standard xtea: rev={rl} name={namekey!r} delta=0x{delta:x} rounds={r}")
                        found.append(("std", rl, namekey, delta, r))
    print("done, hits:", len(found))

if __name__ == "__main__":
    main()
