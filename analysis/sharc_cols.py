lines = open(r"D:\x32\analysis\summary.txt", encoding="utf-8",
             errors="replace").read().splitlines()

# header line for Table 2-14b bits 26..0 is line index 1634 (0-based)
hdr = lines[1634]
print(repr(hdr))

# extract bit-number columns
cols = []
i = 0
while i < len(hdr):
    if hdr[i] != ' ':
        j = i
        while j < len(hdr) and hdr[j] != ' ':
            j += 1
        tok = hdr[i:j]
        if tok.isdigit():
            cols.append((int(tok), i, j - 1))
        i = j
    else:
        i += 1
print("bit -> char range:")
for b, a, z in cols:
    print(f"  {b}: chars {a}-{z}")


def span(line_idx):
    line = lines[line_idx]
    print(f"\nline {line_idx}: {line!r}")
    # find non-space tokens not part of spaces
    i = 0
    while i < len(line):
        if line[i] != ' ':
            j = i
            while j < len(line) and line[j] != ' ':
                j += 1
            tok = line[i:j]
            bits = [b for b, a, z in cols if i <= (a + z) // 2 <= j - 1]
            print(f"   token {tok!r} at chars {i}-{j - 1} -> bits {bits}")
            i = j
        else:
            i += 1


for li in (1637, 1642, 1647, 1652, 1657, 1662, 1667, 1672):
    span(li)
