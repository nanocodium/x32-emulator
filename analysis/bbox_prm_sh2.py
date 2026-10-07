import re

WORDS = re.compile(
    r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" '
    r'yMax="([\d.]+)">([^<]*)</word>')

data = open(r"D:\x32\analysis\prm.xml", encoding="utf-8", errors="replace").read()
pages = re.findall(r"<page[^>]*>(.*?)</page>", data, re.S)

hits = []
for pi, p in enumerate(pages):
    if "Immediate Opcodes" in p or ("Shifter" in p and "BTST" in p):
        hits.append(pi)
print("candidate pages:", hits)
for pi in hits:
    print(f"===== page {pi} =====")
    toks = [(float(a), float(b), float(c), float(d), t)
            for a, b, c, d, t in WORDS.findall(pages[pi])]
    rows = {}
    for x1, y1, x2, y2, t in toks:
        rows.setdefault(round(y1), []).append((x1, x2, t))
    for y in sorted(rows):
        line = " ".join(t for _, _, t in sorted(rows[y]))
        if line.strip():
            print(f"y={y}: {line}")
