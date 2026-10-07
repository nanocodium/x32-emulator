import struct, hashlib, sys, itertools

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

def decrypt(data, key16, rounds=4, delta=0x9E3779B9, mode="rolling", step=0):
    k = list(struct.unpack("<IIII", key16))
    buf = bytearray(data)
    total = u32(delta * rounds)
    prev_c = (0, 0)
    prev_p = (0, 0)
    for off in range(0, len(buf) - 7, 8):
        c0, c1 = struct.unpack_from("<II", buf, off)
        kk = list(k)
        if mode == "cbc":
            d0, d1 = xtea_dec_block(c0, c1, kk, rounds, delta, u32(delta*rounds))
            d0 ^= prev_c[0]; d1 ^= prev_c[1]
        elif mode == "pcbc":
            d0, d1 = xtea_dec_block(c0, c1, kk, rounds, delta, u32(delta*rounds))
            d0 ^= prev_p[0]; d1 ^= prev_p[1]
        elif mode == "carry":
            d0, d1 = xtea_dec_block(c0, c1, kk, rounds, delta, total)
        elif mode == "rolling":
            d0, d1 = xtea_dec_block(c0, c1, kk, rounds, delta, u32(delta*rounds))
        elif mode == "rolling_step_pre":
            d0, d1 = xtea_dec_block(c0, c1, kk, rounds, delta, u32(delta*rounds))
        d0 = u32(d0); d1 = u32(d1)
        struct.pack_into("<II", buf, off, d0, d1)
        prev_c = (c0, c1)
        prev_p = (d0, d1)
        if mode == "rolling":
            k[0] = u32(k[0] + ((step >> 24) & 0xFF))
            k[1] = u32(k[1] + ((step >> 16) & 0xFF))
            k[2] = u32(k[2] + ((step >> 8) & 0xFF))
            k[3] = u32(k[3] + (step & 0xFF))
        elif mode == "rolling_step_pre":
            k[0] = u32(k[0] + ((step >> 24) & 0xFF))
            k[1] = u32(k[1] + ((step >> 16) & 0xFF))
            k[2] = u32(k[2] + ((step >> 8) & 0xFF))
            k[3] = u32(k[3] + (step & 0xFF))
        if mode == "carry":
            total = u32(total - delta * rounds)
    return bytes(buf)

def main():
    img = open(r"D:\x32\firmware\X32_Firmware_4.13.update", "rb").read()
    n = struct.unpack_from("<I", img, 88)[0]
    rev = img[0:88].split(b"\x00")[0]
    members = {}
    for i in range(n):
        off = 128 + i*128
        name = img[off:off+88].split(b"\x00")[0].decode()
        block, size = struct.unpack_from("<II", img, off+88)
        members[name] = (i, block, size, img[block*512:block*512+size], img[off+96:off+112])
    i, block, size, data, md5a = members["logo/X32.bmp"]
    key = hashlib.md5(rev + b"logo/X32.bmp" + SEED).digest()
    expect8 = bytes.fromhex("0000360000002800")
    packsize = struct.unpack_from("<I", img, 92)[0]

    steps = {"0": 0, "1": 1, "blk": block, "size": size, "nfiles": n, "pack": packsize,
             "feed": 0xFEEDCAFE, "std": 0x9E3779B9, "wing": 0x37B99E79, "c846": 0xC8466187}
    found = False
    for mode in ("rolling", "carry", "cbc", "pcbc"):
        for sname, step in (steps.items() if mode in ("rolling",) else [("na", 0)]):
            pt = decrypt(data[:32], key, 4, mode=mode, step=step)
            ok = pt[8:16] == expect8
            if ok:
                print(f"BLOCK2 MATCH mode={mode} step={sname} pt={pt[:32].hex()}")
                found = True
            elif pt[8:12] == b"\x00\x00\x36\x00":
                print(f"partial mode={mode} step={sname} {pt[:24].hex()}")
    if not found:
        print("no block2 match in initial set; dumping samples:")
        for mode in ("rolling", "carry", "cbc", "pcbc"):
            pt = decrypt(data[:24], key, 4, mode=mode, step=block)
            print(mode, pt[:24].hex())
    # also try rounds variations with cbc
    for r in (4, 5, 6, 7, 8, 9, 16, 32):
        pt = decrypt(data[:24], key, r, mode="cbc")
        if pt[8:12] == b"\x00\x00\x36\x00":
            print("CBC partial rounds", r, pt[:24].hex())

if __name__ == "__main__":
    main()
