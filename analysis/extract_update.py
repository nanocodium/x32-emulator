import struct, sys, os, hashlib, zlib

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

def load_entries(path):
    data = open(path, "rb").read()
    ver = data[0:32].split(b"\x00")[0].decode("ascii", "replace")
    off, entries = 0x58, []
    while off + 128 <= len(data):
        flags, size = struct.unpack_from("<II", data, off)
        digest = data[off+8:off+40]
        name = data[off+40:off+128].split(b"\x00")[0].decode("ascii", "replace")
        if not name:
            break
        entries.append({"off": off, "flags": flags, "size": size, "sha": digest, "name": name})
        off += 128
    return data, ver, off, entries

def find_start(data, entries):
    e0 = entries[0]
    for o in range(0x62d8, 0x20000):
        if hashlib.sha256(data[o:o + e0["size"]]).digest() == e0["sha"]:
            return o
    return None

def main(path, outdir):
    data, ver, table_end, entries = load_entries(path)
    print(f"{path}: version={ver!r} entries={len(entries)} table_end=0x{table_end:x}")
    start = find_start(data, entries)
    print(f"first file data starts at 0x{start:x}" if start else "first file start NOT found")
    if start is None:
        return
    # try contiguous layout from start
    cur = start
    ok = 0
    for e in entries:
        e["data_off"] = cur
        good = hashlib.sha256(data[cur:cur+e["size"]]).digest() == e["sha"]
        e["sha_ok"] = good
        e["crc32"] = zlib.crc32(data[cur:cur+e["size"]]) & 0xffffffff
        ok += good
        cur += e["size"]
    print(f"contiguous layout: {ok}/{len(entries)} sha256 verified; end=0x{cur:x} file=0x{len(data):x}")
    if ok != len(entries):
        # try 16-byte alignment
        cur, ok2 = start, 0
        for e in entries:
            e["data_off16"] = cur
            good = hashlib.sha256(data[cur:cur+e["size"]]).digest() == e["sha"]
            e["sha_ok16"] = good
            ok2 += good
            cur = (cur + e["size"] + 15) & ~15
        print(f"16-byte aligned layout: {ok2}/{len(entries)} verified; end=0x{cur:x}")
    # flags vs crc32
    matches = sum(1 for e in entries if e["crc32"] == e["flags"])
    print(f"flags==crc32 matches: {matches}/{len(entries)}")
    os.makedirs(outdir, exist_ok=True)
    key = "data_off" if ok == len(entries) else "data_off16"
    for e in entries:
        dst = os.path.join(outdir, e["name"])
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, "wb") as f:
            f.write(data[e[key]:e[key]+e["size"]])
    print(f"extracted to {outdir}")
    return entries

if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
