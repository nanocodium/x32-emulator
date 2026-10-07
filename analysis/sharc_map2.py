import re

pat = re.compile(
    r"@([0-9a-f]+) #([0-9a-f]{2}) (\S+)\s+count=(\d+)\s+addr=0x([0-9a-f]+)")

for name in ("mix", "fx"):
    path = rf"D:\x32\analysis\{name}_sections.txt"
    secs = []
    for line in open(path, encoding="utf-8", errors="replace"):
        m = pat.search(line)
        if m:
            off, tag, tname, count, addr = m.groups()
            secs.append((int(addr, 16), int(count), tname))
    secs = [s for s in secs if s[2] != "FINAL_INIT"]
    secs.sort()
    # merge intervals per address space region
    merged = []
    for addr, count, tname in secs:
        if merged and addr <= merged[-1][1]:
            merged[-1][1] = max(merged[-1][1], addr + count)
            merged[-1][2].add(tname)
        else:
            merged.append([addr, addr + count, {tname}])
    print(f"{name}:")
    total = 0
    for a, b, kinds in merged:
        total += b - a
        print(f"  region 0x{a:06x}-0x{b:06x}  {b - a:6d} words  "
              f"{', '.join(sorted(kinds))}")
    print(f"  total covered: {total} words / {total * 6 / 1024:.1f} KiB "
          f"(48-bit) ... {total * 4 / 1024:.1f} KiB (32-bit)")
