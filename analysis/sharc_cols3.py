lines = open(r"D:\x32\analysis\summary.txt", encoding="utf-8",
             errors="replace").read().splitlines()

hdr_idx = next(i for i, l in enumerate(lines) if l.startswith("26 25 24"))
hdr = lines[hdr_idx]


def char_bit(ch):
    # header: "26 25 24 ..." -> each digit at char 3*(26-b) + offset
    # find by scanning tokens
    i = 0
    while i < len(hdr):
        if hdr[i] != ' ':
            j = i
            while j < len(hdr) and hdr[j] != ' ':
                j += 1
            tok = hdr[i:j]
            if tok.isdigit() and i <= ch <= j - 1:
                return int(tok)
            i = j
        else:
            i += 1
    return None


for idx in list(range(1668, 1700)) + list(range(1570, 1607)):
    l = lines[idx]
    if not l.strip():
        continue
    toks = []
    i = 0
    while i < len(l):
        if l[i] != ' ':
            j = i
            while j < len(l) and l[j] != ' ':
                j += 1
            toks.append((l[i:j], i, j - 1))
            i = j
        else:
            i += 1
    desc = " ".join(t[0] for t in toks)
    mapped = []
    for t, a, z in toks:
        span = [b for b in range(26, -1, -1)
                if char_bit(a + (0 if len(t) > 6 else 0)) is not None]
        b1, b2 = char_bit(a), char_bit(z)
        mapped.append(f"{t}@{b1}-{b2}")
    print(f"{idx}: {desc}")
    print(f"     {' '.join(mapped)}")
