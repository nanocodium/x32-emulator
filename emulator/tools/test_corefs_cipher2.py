import hashlib
import struct

DELTA = 0x9E3779B9
ROUNDS = 4
SUFFIX = b" - designed by Thomas Zint - "

img = open(r"D:\x32\emulator\run\sd_core.img", "rb").read()
base2 = 0x600000
plain = img[base2 + 1020 * 512:base2 + 1020 * 512 + 512]
fw_out = open(r"D:\x32\emulator\run4\fwread_0.bin", "rb").read()

key = hashlib.md5(b"corefs" + b"logo/X32.bmp" + SUFFIX).digest()
words = list(struct.unpack("<4I", key))
print("python key words:", [hex(w) for w in words])
print("runtime base key:", ["0x4ccfc5ff", "0x2a8b046d", "0xd324f35e", "0x91373388"])
print("key match:", words == [0x4CCFC5FF, 0x2A8B046D, 0xD324F35E, 0x91373388])


def f(x):
    return ((((x << 4) & 0xFFFFFFFF) ^ (x >> 5)) + x) & 0xFFFFFFFF


def adv(k, step):
    k[0] = (k[0] + ((step >> 24) & 0xFF)) & 0xFFFFFFFF
    k[1] = (k[1] + ((step >> 16) & 0xFF)) & 0xFFFFFFFF
    k[2] = (k[2] + ((step >> 8) & 0xFF)) & 0xFFFFFFFF
    k[3] = (k[3] + (step & 0xFF)) & 0xFFFFFFFF


def decrypt(buf, key, seed, steps_per_block):
    out = bytearray(buf)
    k = list(struct.unpack("<4I", key))
    for off in range(0, len(out) - 7, 8):
        v0, v1 = struct.unpack_from("<2I", out, off)
        s = (DELTA * ROUNDS) & 0xFFFFFFFF
        for _ in range(ROUNDS):
            v1 = (v1 - (f(v0) ^ ((s + k[(s >> 11) & 3]) & 0xFFFFFFFF))) & 0xFFFFFFFF
            s = (s - DELTA) & 0xFFFFFFFF
            v0 = (v0 - (f(v1) ^ ((s + k[s & 3]) & 0xFFFFFFFF))) & 0xFFFFFFFF
        struct.pack_into("<2I", out, off, v0, v1)
        for _ in range(steps_per_block):
            adv(k, seed)
    return bytes(out), k


out, kend = decrypt(plain, key, 1020, 2)
print("decrypt(P) == fw G:", out == fw_out)
if out != fw_out:
    for i in range(0, 512, 8):
        if out[i:i + 8] != fw_out[i:i + 8]:
            print("first block diff at", i)
            print(" ours:", out[i:i + 8].hex())
            print(" fw  :", fw_out[i:i + 8].hex())
            break

# current key after 256 blocks with 2 steps = base + 512 steps
kk = list(struct.unpack("<4I", key))
for _ in range(256 * 2):
    adv(kk, 1020)
print("predicted end key:", [hex(w) for w in kk])
print("runtime end key  :", ["0x4ccfc5ff", "0x2a8b046d", "0xd324f95e", "0x91392b88"])
