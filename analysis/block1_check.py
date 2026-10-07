import struct, hashlib, sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
MASK = 0xFFFFFFFF
SEED = b" - designed by Thomas Zint - "

def u32(x): return x & MASK

def dec(v0, v1, k, r=4, delta=0x9E3779B9):
    total = u32(delta * r)
    for _ in range(r):
        v1 = u32(v1 - ((u32(((v0 << 4) ^ (v0 >> 5)) + v0) ^ u32(total + k[(total >> 11) & 3]))))
        total = u32(total - delta)
        v0 = u32(v0 - ((u32(((v1 << 4) ^ (v1 >> 5)) + v1) ^ u32(total + k[total & 3]))))
    return v0, v1

img = open(r"D:\x32\firmware\X32_Firmware_4.13.update", "rb").read()
n = struct.unpack_from("<I", img, 88)[0]
rev = img[0:88].split(b"\x00")[0]
print("rev", rev)
bmpok = 0
for i in range(n):
    off = 128 + i*128
    name = img[off:off+88].split(b"\x00")[0].decode("ascii", "replace")
    block, size = struct.unpack_from("<II", img, off+88)
    if not name.startswith("logo/"):
        continue
    data = img[block*512:block*512+size]
    k = list(struct.unpack("<IIII", hashlib.md5(rev + name.encode() + SEED).digest()))
    v0, v1 = struct.unpack_from("<II", data, 0)
    d0, d1 = dec(v0, v1, k)
    pt = struct.pack("<II", d0, d1)
    ok = pt[0:2] == b"BM" and struct.unpack_from("<I", pt, 2)[0] == size
    bmpok += ok
    status = "BMP-OK" if ok else "bad"
    print(f"{name:20s} size={size:8d} block1={pt.hex()} {status}")
print("bmp block1 ok:", bmpok)
for want in ["styles/ablesque.rsrc.z", "prefs/sysprefs", "prefs/eq4band.init", "binary/cheditC_C.bin", "libs/libchan/BBM Bass.chn", "binary/fpga_image_48k_xilinx"]:
    for i in range(n):
        off = 128 + i*128
        name = img[off:off+88].split(b"\x00")[0].decode("ascii", "replace")
        block, size = struct.unpack_from("<II", img, off+88)
        if name == want:
            data = img[block*512:block*512+size]
            k = list(struct.unpack("<IIII", hashlib.md5(rev + name.encode() + SEED).digest()))
            v0, v1 = struct.unpack_from("<II", data, 0)
            d0, d1 = dec(v0, v1, k)
            pt = struct.pack("<II", d0, d1)
            asc = "".join(chr(c) if 32 <= c < 127 else "." for c in pt)
            print(f"{want:32s} {pt.hex()} | {asc}")
