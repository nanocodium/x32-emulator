import struct, hashlib, sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

SEED = b" - designed by Thomas Zint - "
MASK = 0xFFFFFFFF

def md5_key(rev, name):
    return hashlib.md5(rev + name + SEED).digest()

def key_words(k, endian="<"):
    return struct.unpack(endian + "IIII", k)

def tea_decrypt_block(v0, v1, k, rounds=32):
    delta = 0x9E3779B9
    s = (delta * rounds) & MASK
    for _ in range(rounds):
        v1 = (v1 - ((((v0 << 4) & MASK) + k[2]) ^ (v0 + s & MASK) ^ ((v0 >> 5) + k[3]))) & MASK
        v0 = (v0 - ((((v1 << 4) & MASK) + k[0]) ^ (v1 + s & MASK) ^ ((v1 >> 5) + k[1]))) & MASK
        s = (s - delta) & MASK
    return v0, v1

def xtea_decrypt_block(v0, v1, k, rounds=64):
    delta = 0x9E3779B9
    s = (delta * rounds) & MASK
    for _ in range(rounds):
        v1 = (v1 - ((((v0 << 4) & MASK) ^ (v0 >> 5)) + v0) ^ (s + k[(s >> 11) & 3])) & MASK
        s = (s - delta) & MASK
        v0 = (v0 - ((((v1 << 4) & MASK) ^ (v1 >> 5)) + v1) ^ (s + k[s & 3])) & MASK
    return v0, v1

def xxtea_decrypt_words(data, k):
    n = len(data)
    if n < 2:
        return data
    v = list(data)
    rounds = 6 + 52 // n
    delta = 0x9E3779B9
    s = (rounds * delta) & MASK
    y = v[0]
    while s:
        e = (s >> 2) & 3
        for p in range(n - 1, 0, -1):
            z = v[p - 1]
            mx = (((z >> 5 ^ y << 2) + (y >> 3 ^ z << 4)) ^ ((s ^ y) + (k[(p & 3) ^ e] ^ z)))
            v[p] = (v[p] - mx) & MASK
            y = v[p]
        p = 0
        z = v[n - 1]
        mx = (((z >> 5 ^ y << 2) + (y >> 3 ^ z << 4)) ^ ((s ^ y) + (k[(p & 3) ^ e] ^ z)))
        v[0] = (v[0] - mx) & MASK
        y = v[0]
        s = (s - delta) & MASK
    return v

def make_crib():
    # BMP: 'BM', bfSize = 139878 (0x22266), reserved 0, offbits 54, dibsize 40
    return struct.pack("<2sIHHI", b"BM", 0x22266, 0, 0, 54) + struct.pack("<I", 40)

def try_file(path, data, size, rev_variants):
    crib = make_crib()
    print(f"file {path} size={size} first16={data[:16].hex()}")
    for label, rev in rev_variants:
        key = md5_key(rev, path.encode())
        for endian in ("<", ">"):
            k = key_words(key, endian)
            for cname, dec in (("tea", tea_decrypt_block), ("xtea", xtea_decrypt_block)):
                v0, v1 = struct.unpack(endian + "II", data[:8])
                d0, d1 = dec(v0, v1, k)
                out = struct.pack(endian + "II", d0, d1)
                if out[:4] == crib[:4]:
                    print(f"  HIT? {label} {cname} {endian}: {out.hex()} vs {crib.hex()}")
            # XXTEA on first N words
            n = min(16, len(data) // 4)
            words = struct.unpack("<" + "I" * n, data[:n*4])
            d = xxtea_decrypt_words(words, k)
            out = struct.pack("<" + "I" * n, *d)
            if out[:4] == crib[:4]:
                print(f"  HIT? {label} xxtea le: {out[:16].hex()} vs {crib[:16].hex()}")
            words = struct.unpack(">" + "I" * n, data[:n*4])
            d = xxtea_decrypt_words(words, k)
            out = struct.pack(">" + "I" * n, *d)
            if out[:4] == crib[:4]:
                print(f"  HIT? {label} xxtea be: {out[:16].hex()} vs {crib[:16].hex()}")

if __name__ == "__main__":
    import os
    base = r"D:\x32\analysis\update_413"
    d = open(r"D:\x32\firmware\X32_Firmware_4.13.update", "rb").read()
    # find entry for logo/X32.bmp
    nfiles = struct.unpack_from("<I", d, 88)[0]
    target = "logo/X32.bmp"
    for i in range(nfiles):
        off = 128 + i*128
        name = d[off:off+88].split(b"\x00")[0].decode()
        block, size = struct.unpack_from("<II", d, off+88)
        if name == target:
            data = d[block*512:block*512+size]
            print(f"{target}: block={block} size={size}")
            header = d[0:88].split(b"\x00")[0]
            variants = [
                ("hdr", header),
                ("hdr-nq", header.strip(b'"')),
                ("hdr87", d[0:87]),
                ("hdr-q87", b'"' + header.strip(b'"') + b'"'),
                ("dev", b"INTERNAL_DEVELOPMENT_VERSION_DO_NOT_DISTRIBUTE"),
            ]
            try_file(target, data, size, variants)
