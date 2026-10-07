import re

lines = open(r"D:\x32\analysis\summary.txt", encoding="utf-8",
             errors="replace").read().splitlines()

# find a header line
hdr_idx = next(i for i, l in enumerate(lines) if l.startswith("26 25 24"))
hdr = lines[hdr_idx]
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


def bits_for(ch):
    best = None
    for b, a, z in cols:
        if a <= ch <= z:
            return [b]
        d = min(abs(ch - a), abs(ch - z))
        if best is None or d < best[0]:
            best = (d, [b])
    return best[1]


# locate the Table 2-14b continuation row block with "<DATA" / RELADDR rows
for i, l in enumerate(lines):
    if "<DATA" in l or re.search(r"RELADDR", l):
        print(f"line {i}: {l!r}")


print("\nfield mapping for interesting rows:")
for i, l in enumerate(lines):
    if "<DATA" in l or "ADDR" in l and "(lower" not in l and "A " in l:
        pass

for idx in range(hdr_idx, min(hdr_idx + 45, len(lines))):
    l = lines[idx]
    if l.strip() == "":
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
    if not toks:
        continue
    desc = " ".join(t[0] for t in toks)
    mapped = ", ".join(
        f"{t[0]}@{bits_for((t[1] + t[2]) // 2)}" for t in toks)
    print(f"{idx}: {desc}\n     {mapped}")
