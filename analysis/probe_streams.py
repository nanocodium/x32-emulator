import struct, zlib, gzip, hashlib, sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

path = r"D:\x32\firmware\X32_Firmware_4.13.update"
d = open(path, "rb").read()

def load_entries(data):
    off, entries = 0x58, []
    while off + 128 <= len(data):
        flags, size = struct.unpack_from("<II", data, off)
        digest = data[off+8:off+40]
        name = data[off+40:off+128].split(b"\x00")[0].decode("ascii", "replace")
        if not name:
            break
        entries.append({"flags": flags, "size": size, "sha": digest, "name": name, "table_off": off})
        off += 128
    return entries, off

entries, table_end = load_entries(d)
by_sha = {e["sha"]: e for e in entries}
by_size = {}
for e in entries:
    by_size.setdefault(e["size"], []).append(e)

sigs = [b"\x78\x9c", b"\x78\x01", b"\x78\xda", b"\x78\x5e", b"\x1f\x8b"]
hits = []
for s in sigs:
    start = 0
    while True:
        i = d.find(s, start)
        if i < 0:
            break
        hits.append((i, s))
        start = i + 1
hits.sort()
print(f"candidate streams: {len(hits)}")

found = 0
for i, s in hits:
    for label, fn in (("zlib", lambda b: zlib.decompress(b)),
                      ("raw", None),
                      ("gzip", None)):
        pass
    # try zlib decompress
    try:
        out = zlib.decompress(d[i:])
    except Exception:
        continue
    sha = hashlib.sha256(out).digest()
    e = by_sha.get(sha)
    if e:
        found += 1
        print(f"MATCH at 0x{i:x} sig={s.hex()} -> {e['name']} size={len(out)} ({e['size']}) flags=0x{e['flags']:x}")
        if found >= 8:
            break
print(f"total matches so far: {found}")
