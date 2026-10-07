lines = open(r"D:\x32\analysis\instgrp1.txt", encoding="utf-8",
             errors="replace").read().splitlines()
# find the Type 1 opcode main row
for i, l in enumerate(lines):
    if l.strip().startswith("001") and "DMI" in l and "DMM" in l:
        main = l
        # header is the previous line starting with 47
        for j in range(i - 1, max(0, i - 6), -1):
            if lines[j].strip().startswith("47 46"):
                hdr = lines[j]
                break
        break

cols = {}
pos = 0
while pos < len(hdr):
    if hdr[pos] != ' ':
        end = pos
        while end < len(hdr) and hdr[end] != ' ':
            end += 1
        tok = hdr[pos:end]
        if tok.isdigit():
            cols[int(tok)] = (pos + end - 1) / 2
        pos = end
    else:
        pos += 1

bits = sorted(cols.items())
c47 = cols[47]
c23 = cols[23]
step = (c23 - c47) / 24
print("header cols:", {b: round(x, 1) for b, x in bits})


def bit_at(ch):
    return 47 - (ch - c47) / step


print("main row repr:", repr(main))
pos = 0
while pos < len(main):
    if main[pos] != ' ':
        end = pos
        while end < len(main) and main[end] != ' ':
            end += 1
        tok = main[pos:end]
        print(f"  {tok!r:12} cols {pos}-{end - 1} -> bits "
              f"{bit_at((pos + end - 1) / 2):5.1f}")
        pos = end
    else:
        pos += 1
