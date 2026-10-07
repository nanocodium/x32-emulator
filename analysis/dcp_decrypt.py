import struct, hashlib, sys, os

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
MASK = 0xFFFFFFFF
SEED = b" - designed by Thomas Zint - "

def u32(x): return x & MASK

def rolling_decrypt(buf, key16, step, rounds=4, delta=0x9E3779B9):
    """WING-style rolling XTEA decrypt, sum offset 0, key += byte_i(step) per 64-bit pair."""
    key = list(struct.unpack("<IIII", key16))
    words = (len(buf) + 3) // 4
    # read all words LE
    w = list(struct.unpack("<" + "I" * words, buf.ljust(words * 4, b"\x00")))
    i = 0
    n = len(w)
    while i < n:
        y = w[i]
        z = w[i + 1] if i + 1 < n else 0
        total = u32(delta * rounds)
        for _ in range(rounds):
            z = u32(z - ((u32(((y << 4) ^ (y >> 5)) + y) ^ u32(total + key[(total >> 11) & 3]))))
            total = u32(total - delta)
            y = u32(y - ((u32(((z << 4) ^ (z >> 5)) + z) ^ u32(total + key[total & 3]))))
        w[i] = y
        if i + 1 < n:
            w[i + 1] = z
        key[0] = u32(key[0] + ((step >> 24) & 0xFF))
        key[1] = u32(key[1] + ((step >> 16) & 0xFF))
        key[2] = u32(key[2] + ((step >> 8) & 0xFF))
        key[3] = u32(key[3] + (step & 0xFF))
        i += 2
    out = struct.pack("<" + "I" * n, *w)
    return out

def process(path, outdir=None, verbose=True):
    img = open(path, "rb").read()
    rev = img[0:88].split(b"\x00")[0]
    n, packsize = struct.unpack_from("<II", img, 88)
    ok = 0
    results = []
    for i in range(n):
        off = 128 + i * 128
        name = img[off:off+88].split(b"\x00")[0].decode("ascii", "replace")
        block, size = struct.unpack_from("<II", img, off+88)
        md5a, md5b = img[off+96:off+112], img[off+112:off+128]
        span = (size + 511) & ~511
        ct = img[block*512: block*512 + span]
        digest = hashlib.md5(rev + name.encode() + SEED).digest()
        pt = rolling_decrypt(bytearray(ct), digest, block)[:size]
        first = pt[:512].ljust(512, b"\x00")
        good = hashlib.md5(pt).digest() == md5b and hashlib.md5(first).digest() == md5a
        ok += good
        results.append((name, size, good, pt))
        if verbose:
            print(f"[{i:3d}] {'OK ' if good else 'BAD'} blk={block:6d} size={size:9d} {name}")
        if outdir and good:
            dst = os.path.join(outdir, name.replace("/", os.sep))
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(dst, "wb") as f:
                f.write(pt)
    print(f"verified {ok}/{n} members")
    return results

if __name__ == "__main__":
    src = sys.argv[1]
    out = sys.argv[2] if len(sys.argv) > 2 else None
    process(src, out, verbose="--quiet" not in sys.argv)
