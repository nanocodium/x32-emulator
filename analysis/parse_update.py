import struct, sys, os, hashlib

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

def parse(path):
    with open(path, "rb") as f:
        data = f.read()
    print(f"== {path}  size={len(data)} (0x{len(data):x})")
    ver = data[0:32].split(b"\x00")[0].decode("ascii", "replace")
    print(f"version string: {ver!r}")
    off = 0x58
    entries = []
    while off + 128 <= len(data):
        flags, size = struct.unpack_from("<II", data, off)
        digest = data[off+8:off+40]
        name = data[off+40:off+128].split(b"\x00")[0].decode("ascii", "replace")
        if not name:
            break
        entries.append((off, flags, size, digest.hex(), name))
        off += 128
    print(f"entries: {len(entries)}, table ends at 0x{off:x}")
    total = sum(e[2] for e in entries)
    print(f"sum(size)={total} (0x{total:x})  file-size-sum=0x{len(data)-total:x}")
    for i, (o, flags, size, digest, name) in enumerate(entries):
        print(f"{i:3d} off=0x{o:06x} flags=0x{flags:08x} size={size:8d} 0x{size:06x} sha256={digest} {name}")
    return data, entries

if __name__ == "__main__":
    for p in sys.argv[1:]:
        parse(p)
        print()
