import struct, hashlib, sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

MASK = 0xFFFFFFFF
SEED = b" - designed by Thomas Zint - "

def u32(x): return x & MASK

def xtea_dec_block(v0, v1, k, rounds, delta=0x9E3779B9, offset=0):
    total = u32(delta * rounds + offset)
    for _ in range(rounds):
        v1 = u32(v1 - ((u32(((v0 << 4) ^ (v0 >> 5)) + v0) ^ u32(total + k[(total >> 11) & 3]))))
        total = u32(total - delta)
        v0 = u32(v0 - ((u32(((v1 << 4) ^ (v1 >> 5)) + v1) ^ u32(total + k[total & 3]))))
    return v0, v1

def decrypt_ecb(data, key16, rounds, delta=0x9E3779B9):
    k = list(struct.unpack("<IIII", key16))
    buf = bytearray(data)
    for off in range(0, len(buf) - 7, 8):
        v0, v1 = struct.unpack_from("<II", buf, off)
        v0, v1 = xtea_dec_block(v0, v1, k, rounds, delta)
        struct.pack_into("<II", buf, off, v0, v1)
    return bytes(buf)

def main():
    img = open(r"D:\x32\firmware\X32_Firmware_4.13.update", "rb").read()
    n = struct.unpack_from("<I", img, 88)[0]
    rev = img[0:88].split(b"\x00")[0]
    target = "logo/X32.bmp"
    for i in range(n):
        off = 128 + i*128
        name = img[off:off+88].split(b"\x00")[0].decode()
        block, size = struct.unpack_from("<II", img, off+88)
        md5a, md5b = img[off+96:off+112], img[off+112:off+128]
        if name == target:
            data = img[block*512:block*512+size]
            key = hashlib.md5(rev + name.encode() + SEED).digest()
            print(f"key={key.hex()}")
            for rounds in (4, 9, 16, 32, 64):
                pt = decrypt_ecb(data, key, rounds)
                okb = hashlib.md5(pt).digest() == md5b
                first = pt[:512].ljust(512, b"\x00")
                oka = hashlib.md5(first).digest() == md5a
                print(f"rounds={rounds}: md5a {'OK' if oka else 'x'} md5b {'OK' if okb else 'x'} head={pt[:32].hex()}")
                if oka and okb:
                    print("FULL VERIFY")
                    break
            # show header
            pt4 = decrypt_ecb(data, key, 4)
            print("first64:", pt4[:64].hex())
            print("ascii:", "".join(chr(c) if 32 <= c < 127 else "." for c in pt4[:64]))

if __name__ == "__main__":
    main()
