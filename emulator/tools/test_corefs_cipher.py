import hashlib
import struct

DELTA = 0x9E3779B9
ROUNDS = 4
SUFFIX = b" - designed by Thomas Zint - "

plain = open(r"D:\x32\emulator\run\sd_core.img", "rb").read()[0x600000 + 3194 * 512:0x600000 + 3194 * 512 + 512]
fw_out = open(r"D:\x32\emulator\run4\fwread_0.bin", "rb").read()


def f(x):
    return (((x << 4) & 0xFFFFFFFF) ^ (x >> 5)) + x & 0xFFFFFFFF


def key_words(digest):
    return list(struct.unpack("<4I", digest))


def adv(k, step):
    k[0] = (k[0] + ((step >> 24) & 0xFF)) & 0xFFFFFFFF
    k[1] = (k[1] + ((step >> 16) & 0xFF)) & 0xFFFFFFFF
    k[2] = (k[2] + ((step >> 8) & 0xFF)) & 0xFFFFFFFF
    k[3] = (k[3] + (step & 0xFF)) & 0xFFFFFFFF


def xtea_decrypt_block(v0, v1, k):
    s = (DELTA * ROUNDS) & 0xFFFFFFFF
    for _ in range(ROUNDS):
        v1 = (v1 - (f(v0) ^ ((s + k[(s >> 11) & 3]) & 0xFFFFFFFF))) & 0xFFFFFFFF
        s = (s - DELTA) & 0xFFFFFFFF
        v0 = (v0 - (f(v1) ^ ((s + k[s & 3]) & 0xFFFFFFFF))) & 0xFFFFFFFF
    return v0, v1


def transform(buf, key, seed, adv_count):
    out = bytearray(buf)
    k = key_words(key)
    for off in range(0, len(buf) - 7, 8):
        v0, v1 = struct.unpack_from("<2I", out, off)
        v0, v1 = xtea_decrypt_block(v0, v1, k)
        struct.pack_into("<2I", out, off, v0, v1)
        for _ in range(adv_count):
            adv(k, seed)
    return bytes(out)


name = b"prefs/sysprefs"
key = hashlib.md5(b"corefs" + name + SUFFIX).digest()
print("key:", key.hex())

for adv_count in (1, 2, 3):
    for seed in (3194, 3193, 3194 + 1, 3194 * 512, 3194 * 128):
        out = transform(plain, key, seed, adv_count)
        tag = "MATCH" if out == fw_out else ""
        if tag or adv_count <= 2:
            print(f"adv={adv_count} seed={seed}: {tag} fw==out {out == fw_out}")

# also try name variations quickly
for alt in (b"corefs/prefs/sysprefs", b"/prefs/sysprefs"):
    k2 = hashlib.md5(b"corefs" + alt + SUFFIX).digest()
    for adv_count in (1, 2):
        for seed in (3194,):
            out = transform(plain, k2, seed, adv_count)
            if out == fw_out:
                print(f"MATCH alt name {alt!r} adv={adv_count} seed={seed}")
