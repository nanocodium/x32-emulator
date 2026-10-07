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
            secs.append((int(off, 16), int(tag, 16), tname, int(count),
                         int(addr, 16)))
    print(f"{name}: {len(secs)} sections")
    from collections import Counter
    kinds = Counter(t for _, _, t, _, _ in secs)
    print("  kinds:", dict(kinds))

    # address continuity: count = address units advanced
    jumps = []
    overlaps = []
    for i in range(len(secs) - 1):
        _, tag, tname, count, addr = secs[i]
        _, ntag, ntname, ncount, naddr = secs[i + 1]
        if naddr != addr + count:
            jumps.append((addr + count, naddr, tname, ntname))
        if naddr < addr + count:
            overlaps.append((addr, naddr, tname, ntname))
    print(f"  continuous: {len(secs) - 1 - len(jumps)}/{len(secs) - 1}, "
          f"jumps: {len(jumps)}, overlaps: {len(overlaps)}")
    for j in jumps[:10]:
        end, naddr, t1, t2 = j
        print(f"    gap end=0x{end:x} -> 0x{naddr:x} "
              f"({naddr - end:+#x}) after {t1} before {t2}")
    for o in overlaps[:10]:
        print(f"    OVERLAP start=0x{o[0]:x} next=0x{o[1]:x} "
              f"({o[0] + 1 - o[1]} past end)")

    # span stats
    lo = min(addr for _, _, _, _, addr in secs)
    hi = max(addr + count for _, _, _, count, addr in secs)
    print(f"  address span: 0x{lo:x} - 0x{hi:x} ({hi - lo} units)")
