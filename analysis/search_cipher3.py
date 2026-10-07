import struct, hashlib, sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

MASK = 0xFFFFFFFF
SEED = b" - designed by Thomas Zint - "
DEV = b"INTERNAL_DEVELOPMENT_VERSION_DO_NOT_DISTRIBUTE"

def u32(x): return x & MASK

def xtea_dec(v0, v1, k, r, delta, offset):
    total = u32(delta * r + offset)
    for _ in range(r):
        v1 = u32(v1 - ((u32(((v0 << 4) ^ (v0 >> 5)) + v0) ^ u32(total + k[(total >> 11) & 3]))))
        total = u32(total - delta)
        v0 = u32(v0 - ((u32(((v1 << 4) ^ (v1 >> 5)) + v1) ^ u32(total + k[total & 3]))))
    return v0, v1

def xtea_enc(v0, v1, k, r, delta, offset):
    total = u32(offset)
    for _ in range(r):
        v0 = u32(v0 + ((u32(((v1 << 4) ^ (v1 >> 5)) + v1) ^ u32(total + k[total & 3]))))
        total = u32(total + delta)
        v1 = u32(v1 + ((u32(((v0 << 4) ^ (v0 >> 5)) + v0) ^ u32(total + k[(total >> 11) & 3]))))
    return v0, v1

def tea_dec(v0, v1, k, r):
    delta = 0x9E3779B9
    total = u32(delta * r)
    for _ in range(r):
        v1 = u32(v1 - ((u32(((v0 << 4) & MASK) + k[2]) ^ u32(v0 + total) ^ u32((v0 >> 5) + k[3]))))
        v0 = u32(v0 - ((u32(((v1 << 4) & MASK) + k[0]) ^ u32(v1 + total) ^ u32((v1 >> 5) + k[1]))))
        total = u32(total - delta)
    return v0, v1

def crib_bm(pt, size):
    return len(pt) >= 6 and pt[0:2] == b"BM" and struct.unpack_from("<I", pt, 2)[0] == size

def crib_other(pt):
    hits = []
    if pt[0:4] == bytes.fromhex("aa995566") or pt[0:8] == bytes.fromhex("ffffffffaa995566"):
        hits.append("XILSYNC")
    if len(pt) >= 14 and pt[0:14] == bytes.fromhex("00090ff00ff00ff00ff000000161"):
        hits.append("XILBIT")
    if pt[0:2] in (b"\x78\x9c", b"\x78\x01", b"\x78\xda", b"\x78\x5e"):
        hits.append("ZLIB")
    if len(pt) >= 10 and pt[0:4] == b"LZ4 ":
        hits.append("LZ4")
    return hits

def rc4(key, n):
    s = list(range(256))
    j = 0
    for i in range(256):
        j = (j + s[i] + key[i % len(key)]) & 0xFF
        s[i], s[j] = s[j], s[i]
    out = bytearray()
    i = j = 0
    for _ in range(n):
        i = (i + 1) & 0xFF
        j = (j + s[i]) & 0xFF
        s[i], s[j] = s[j], s[i]
        out.append(s[(s[i] + s[j]) & 0xFF])
    return bytes(out)

def md5ctr(key, n, start=0):
    out = b""
    c = start
    while len(out) < n:
        out += hashlib.md5(key + struct.pack("<I", c)).digest()
        c += 1
    return out[:n]

def key_variants(rev, name, size, block):
    inputs = {
        "rev+name+seed": rev + name + SEED,
        "rev87+name+seed": rev[:87] + name + SEED,
        "rev88+name+seed": rev + b"\x00" * (88 - len(rev)) + name + SEED,
        "name+rev+seed": name + rev + SEED,
        "rev+name": rev + name,
        "name+seed": name + SEED,
        "rev+name+seedZ": rev + name + b" - designed by T. Zint - ",
        "rev+name+seedNU": rev + name + b"Thomas_Zint",
        "rev+name+blk": rev + name + struct.pack("<I", block),
        "rev+name+size": rev + name + struct.pack("<I", size),
        "rev+name+seed+blk": rev + name + SEED + struct.pack("<I", block),
        "dev+name+seed": DEV + name + SEED,
    }
    return inputs

def main():
    img = open(r"D:\x32\firmware\X32_Firmware_4.13.update", "rb").read()
    n = struct.unpack_from("<I", img, 88)[0]
    rev = img[0:88].split(b"\x00")[0]
    members = {}
    for i in range(n):
        off = 128 + i*128
        name = img[off:off+88].split(b"\x00")[0].decode()
        block, size = struct.unpack_from("<II", img, off+88)
        members[name] = (i, block, size, img[block*512:block*512+size])

    targets = ["logo/X32.bmp", "binary/fpga_image_48k_xilinx", "styles/ablesque.rsrc.z"]
    hits = 0
    deltas = [0x37B99E79, 0x9E3779B9]
    rounds_list = list(range(1, 17)) + [18, 20, 24, 28, 32, 40, 48, 56, 64, 72, 128]
    for tname in targets:
        i, block, size, data = members[tname]
        for nm in (tname.encode(), tname.split("/")[-1].encode()):
            for ktag, blob in key_variants(rev, nm, size, block).items():
                digest = hashlib.md5(blob).digest()
                for kbytes in (digest, digest[::-1]):
                    for endian in ("<", ">"):
                        k = list(struct.unpack(endian + "IIII", kbytes))
                        c0, c1 = struct.unpack_from("<II", data, 0)
                        # decrypt directions
                        for delta in deltas:
                            for r in rounds_list:
                                for oc in (0, 0x2A):
                                    for ord_ in (0, 1):
                                        if ord_ == 0:
                                            d0, d1 = xtea_dec(c0, c1, k, r, delta, oc)
                                        else:
                                            d1, d0 = xtea_dec(c1, c0, k, r, delta, oc)
                                        pt = struct.pack("<II", d0, d1)
                                        if crib_bm(pt, size) or crib_other(pt):
                                            print(f"HIT dec {tname} {ktag} rev={len(blob)} end={endian} delta=0x{delta:x} r={r} off=0x{oc:x} ord={ord_} {pt[:16].hex()}")
                                            hits += 1
                                        # encrypt direction as keystream (CFB/OFB/CTR first block)
                                        if ord_ == 0:
                                            e0, e1 = xtea_enc(c0, c1, k, r, delta, oc)
                                        else:
                                            e1, e0 = xtea_enc(c1, c0, k, r, delta, oc)
                                        ks = struct.pack("<II", e0, e1)
                                        pt = bytes(a ^ b for a, b in zip(data[:16], ks))
                                        if crib_bm(pt, size) or crib_other(pt):
                                            print(f"HIT xor {tname} {ktag} end={endian} delta=0x{delta:x} r={r} off=0x{oc:x} ord={ord_} {pt[:16].hex()}")
                                            hits += 1
                        # tea
                        for r in (8, 16, 32, 64):
                            for ord_ in (0, 1):
                                if ord_ == 0:
                                    d0, d1 = tea_dec(c0, c1, k, r)
                                else:
                                    d1, d0 = tea_dec(c1, c0, k, r)
                                pt = struct.pack("<II", d0, d1)
                                if crib_bm(pt, size) or crib_other(pt):
                                    print(f"HIT tea {tname} {ktag} end={endian} r={r} ord={ord_}")
                                    hits += 1
                        # md5-CTR / rc4
                        for start in (0, 1, block, size & 0xffffffff):
                            ks = md5ctr(kbytes, 16, start)
                            pt = bytes(a ^ b for a, b in zip(data[:16], ks))
                            if crib_bm(pt, size) or crib_other(pt):
                                print(f"HIT md5ctr {tname} {ktag} end={endian} start={start}")
                                hits += 1
                        ks = rc4(kbytes, 16)
                        pt = bytes(a ^ b for a, b in zip(data[:16], ks))
                        if crib_bm(pt, size) or crib_other(pt):
                            print(f"HIT rc4 {tname} {ktag} end={endian}")
                            hits += 1
        print(f"--- {tname} hits={hits}")
    print("TOTAL", hits)

if __name__ == "__main__":
    main()
