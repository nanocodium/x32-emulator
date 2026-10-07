import struct, hashlib, sys, os

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

BLOCK = 512
HDR = 128
ENTRY = 128

def parse(path):
    d = open(path, "rb").read()
    rev = d[0:88].split(b"\x00")[0].decode("ascii", "replace")
    nfiles, packsize = struct.unpack_from("<II", d, 88)
    img_md5 = d[96:112]
    dir_md5 = d[112:128]
    print(f"image : {path}")
    print(f"  size      : {len(d)} bytes = {len(d)//512} blocks (packsize hdr={packsize})")
    print(f"  revision  : {rev!r}")
    print(f"  nfiles    : {nfiles}")
    print(f"  img md5   : {img_md5.hex()}")
    print(f"  dir md5   : {dir_md5.hex()}")
    entries = []
    for i in range(nfiles):
        off = HDR + i * ENTRY
        name = d[off:off+88].split(b"\x00")[0].decode("ascii", "replace")
        block, size = struct.unpack_from("<II", d, off+88)
        md5a, md5b = d[off+96:off+112], d[off+112:off+128]
        entries.append((name, block, size, md5a, md5b))
    return d, rev, nfiles, packsize, entries

def extract(path, outdir):
    d, rev, nfiles, packsize, entries = parse(path)
    os.makedirs(outdir, exist_ok=True)
    okbad, errors = 0, []
    cur = None
    for i, (name, block, size, md5a, md5b) in enumerate(entries):
        data = d[block*BLOCK: block*BLOCK+size]
        got_b = hashlib.md5(data).digest()
        first = data[:512].ljust(512, b"\x00")
        got_a = hashlib.md5(first).digest()
        flag = "OK"
        if got_b != md5b or got_a != md5a or len(data) != size:
            flag = "MISMATCH"
            errors.append((i, name, block, size))
        else:
            okbad += 1
        dst = os.path.join(outdir, name.replace("/", os.sep))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        open(dst, "wb").write(data)
        print(f"  [{i:3d}] blk={block:6d} off=0x{block*512:07x} size={size:8d} md5a={'ok' if got_a==md5a else 'BAD'} md5b={'ok' if got_b==md5b else 'BAD'} {name}")
    print(f"verified {okbad}/{len(entries)} files; {len(errors)} mismatches")
    return errors

if __name__ == "__main__":
    extract(sys.argv[1], sys.argv[2])
