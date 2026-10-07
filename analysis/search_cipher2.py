import struct, hashlib, sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

MASK = 0xFFFFFFFF
SEED = b" - designed by Thomas Zint - "
MD5S = b"DCP bootloader"
DEV = b"INTERNAL_DEVELOPMENT_VERSION_DO_NOT_DISTRIBUTE"

def u32(x): return x & MASK

def test_cribs(pt, size):
    hits = []
    if len(pt) >= 6 and pt[0:2] == b"BM" and struct.unpack_from("<I", pt, 2)[0] == size:
        hits.append("BM+size")
    if len(pt) >= 14 and pt[0:14] == bytes.fromhex("00090ff00ff00ff00ff000000161"):
        hits.append("XILINX-BIT")
    if len(pt) >= 4 and pt[0:4] == bytes.fromhex("aa995566"):
        hits.append("XIL-SYNC")
    if len(pt) >= 8 and pt[0:8] == bytes.fromhex("ffffffffaa995566"):
        hits.append("XIL-SYNC-FF")
    if len(pt) >= 2 and pt[0:2] in (b"\x78\x9c", b"\x78\x01", b"\x78\xda", b"\x78\x5e"):
        hits.append("ZLIB")
    return hits

def xtea_dec_block(v0, v1, k, rounds, delta, offset):
    total = u32(delta * rounds + offset)
    for _ in range(rounds):
        v1 = u32(v1 - ((u32(((v0 << 4) ^ (v0 >> 5)) + v0) ^ u32(total + k[(total >> 11) & 3]))))
        total = u32(total - delta)
        v0 = u32(v0 - ((u32(((v1 << 4) ^ (v1 >> 5)) + v1) ^ u32(total + k[total & 3]))))
    return v0, v1

def xxtea_decrypt(words, k):
    n = len(words)
    if n < 2:
        return words
    v = list(words)
    rounds = 6 + 52 // n
    delta = 0x9E3779B9
    s = u32(rounds * delta)
    y = v[0]
    while s:
        e = (s >> 2) & 3
        for p in range(n - 1, 0, -1):
            z = v[p - 1]
            v[p] = u32(v[p] - ((u32((z >> 5) ^ u32(y << 2)) + u32((y >> 3) ^ u32(z << 4))) ^ u32((s ^ y) + (k[(p & 3) ^ e] ^ z))))
            y = v[p]
        z = v[n - 1]
        v[0] = u32(v[0] - ((u32((z >> 5) ^ u32(y << 2)) + u32((y >> 3) ^ u32(z << 4))) ^ u32((s ^ y) + (k[e] ^ z))))
        y = v[0]
        s = u32(s - delta)
    return v

def rolling_decrypt(buf, base_key, rounds, delta, step, offset, advance_mode, swap, pre_advance=0):
    key = list(struct.unpack("<IIII", base_key))
    def adv(mult=1):
        key[0] = u32(key[0] + ((step >> 24) & 0xFF) * mult)
        key[1] = u32(key[1] + ((step >> 16) & 0xFF) * mult)
        key[2] = u32(key[2] + ((step >> 8) & 0xFF) * mult)
        key[3] = u32(key[3] + (step & 0xFF) * mult)
    for _ in range(pre_advance):
        adv()
    n = len(buf)
    off = 0
    wl = n // 4
    per_block = 0
    while wl > 0:
        y = struct.unpack_from("<I", buf, off)[0]
        z = struct.unpack_from("<I", buf, off + 4)[0] if wl > 1 else 0
        total = u32(delta * rounds + offset)
        while True:
            if swap:
                y = u32(y - ((u32(((z >> 5) ^ (z << 4)) + z) ^ u32(total + key[total & 3]))))
                total = u32(total - delta)
                z = u32(z - ((u32(((y >> 5) ^ (y << 4)) + y) ^ u32(total + key[(total >> 11) & 3]))))
            else:
                z = u32(z - ((u32(((y >> 5) ^ (y << 4)) + y) ^ u32(total + key[(total >> 11) & 3]))))
                total = u32(total - delta)
                y = u32(y - ((u32(((z >> 5) ^ (z << 4)) + z) ^ u32(total + key[total & 3]))))
            if total == offset:
                break
        struct.pack_into("<I", buf, off, y)
        off += 4
        wl -= 1
        if wl > 0:
            struct.pack_into("<I", buf, off, z)
            off += 4
            wl -= 1
        if advance_mode == "pair":
            adv()
        elif advance_mode == "block512":
            per_block += 8
            if per_block >= 512:
                per_block = 0
                adv()
        elif advance_mode == "word":
            adv()
    return buf

def key_digests(rev, name_variants):
    out = []
    for tag, blob in [
        ("rev+name+seed", rev + name_variants + SEED),
        ("name+rev+seed", name_variants + rev + SEED),
        ("rev+name", rev + name_variants),
        ("name+seed", name_variants + SEED),
        ("rev+name+md5s", rev + name_variants + MD5S),
        ("dev+name+seed", DEV + name_variants + SEED),
    ]:
        out.append((tag, hashlib.md5(blob).digest()))
    return out

def main():
    img = open(r"D:\x32\firmware\X32_Firmware_4.13.update", "rb").read()
    n = struct.unpack_from("<I", img, 88)[0]
    packsize = struct.unpack_from("<I", img, 92)[0]
    rev = img[0:88].split(b"\x00")[0]
    members = {}
    for i in range(n):
        off = 128 + i*128
        name = img[off:off+88].split(b"\x00")[0].decode()
        block, size = struct.unpack_from("<II", img, off+88)
        members[name] = (i, block, size, img[block*512:block*512+size])

    targets = ["logo/X32.bmp", "binary/fpga_image_48k_xilinx", "binary/fpga_image_48k_lattice", "styles/ablesque.rsrc.z", "binary/cheditC_C.bin"]
    hits = 0
    for tname in targets:
        i, block, size, data = members[tname]
        short = bytearray(data[:64])
        name_variants = [tname.encode(), tname.split("/")[-1].encode()]
        for nm in name_variants:
            for ktag, digest in key_digests(rev, nm):
                for endian in ("<", ">"):
                    k = list(struct.unpack(endian + "IIII", digest))
                    # ECB-style first-4-blocks
                    for delta in (0x37B99E79, 0x9E3779B9):
                        for r in list(range(1, 17)) + [24, 32, 48, 64]:
                            for offc in (0, 0x2A):
                                for swap in (False, True):
                                    buf = bytearray(data[:64])
                                    kk = list(k)
                                    for blk in range(4):
                                        v0, v1 = struct.unpack_from("<II", buf, blk*8)
                                        v0, v1 = xtea_dec_block(v0, v1, kk, r, delta, offc) if not swap else xtea_dec_block(v1, v0, kk, r, delta, offc)[::-1]
                                        struct.pack_into("<II", buf, blk*8, v0, v1)
                                    h = test_cribs(bytes(buf), size)
                                    if h:
                                        print(f"HIT ecb {tname} key={ktag} name={nm!r} end={endian} delta=0x{delta:x} r={r} off=0x{offc:x} swap={swap} {h}")
                                        hits += 1
                # XXTEA whole-file (limit to 256KB for speed)
                for endian in ("<", ">"):
                    k = list(struct.unpack(endian + "IIII", digest))
                    buf = data[:min(len(data), 1 << 18)]
                    words = list(struct.unpack(endian + "I" * (len(buf) // 4), buf[:len(buf)//4*4]))
                    out = xxtea_decrypt(words, k)
                    pt = struct.pack(endian + "I" * len(out), *out)
                    h = test_cribs(pt, size)
                    if h:
                        print(f"HIT xxtea {tname} key={ktag} name={nm!r} end={endian} {h}")
                        hits += 1
                # rolling family
                for delta in (0x37B99E79, 0x9E3779B9):
                    for r in list(range(1, 17)) + [24, 32, 64]:
                        for offc in (0, 0x2A):
                            for stepname, step in (("blk", block), ("size", size), ("nfiles", n), ("pack", packsize), ("feed", 0xFEEDCAFE), ("zero", 0)):
                                for adv in ("pair", "block512"):
                                    for pre in (0, 1):
                                        for swap in (False, True):
                                            buf = bytearray(data[:64])
                                            try:
                                                rolling_decrypt(buf, digest, r, delta, step, offc, adv, swap, pre)
                                            except Exception:
                                                continue
                                            h = test_cribs(bytes(buf), size)
                                            if h:
                                                print(f"HIT rolling {tname} key={ktag} name={nm!r} delta=0x{delta:x} r={r} off=0x{offc:x} step={stepname} adv={adv} pre={pre} swap={swap} {h}")
                                                hits += 1
        print(f"--- done {tname} hits={hits}")
    print("TOTAL HITS", hits)

if __name__ == "__main__":
    main()
