import struct, os, sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
base = r"D:\x32\analysis\decrypted_413\binary"
print(f"{'file':26s} {'len':>9s} {'@0x20':>9s} match  sp/pc or magic")
for f in sorted(os.listdir(base)):
    p = os.path.join(base, f)
    d = open(p, "rb").read()
    sp, pc = struct.unpack_from("<II", d, 0)
    size20 = struct.unpack_from("<I", d, 0x20)[0]
    # crc32 of everything after header? just report
    w24 = struct.unpack_from("<I", d, 0x24)[0]
    w28 = struct.unpack_from("<I", d, 0x28)[0]
    w38 = struct.unpack_from("<I", d, 0x38)[0]
    match = "SIZE-OK" if size20 == len(d) else ""
    kind = ""
    if sp == 0x20004000:
        kind = f"CortexM? sp=0x{sp:08x} pc=0x{pc:08x}"
    elif d[:8] == b"\x00" * 8:
        kind = "SHARC LDR (zeros)"
    print(f"{f:26s} {len(d):9d} {size20:9d} {match:8s} {kind} @24=0x{w24:08x} @28=0x{w28:08x} @38=0x{w38:08x}")
