import re

WORDS = re.compile(
    r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" '
    r'yMax="([\d.]+)">([^<]*)</word>')

data = open(r"D:\x32\analysis\prm.xml", encoding="utf-8", errors="replace").read()
pages = re.findall(r"<page[^>]*>(.*?)</page>", data, re.S)
p = pages[371]
toks = [(float(a), float(b), float(c), float(d), t)
        for a, b, c, d, t in WORDS.findall(p)]
rows = {}
for x1, y1, x2, y2, t in toks:
    rows.setdefault(round(y1), []).append((x1, x2, t))
ys = sorted(rows)
for y in ys:
    line = " ".join(t for _, _, t in sorted(rows[y]))
    print(f"y={y}: {line}")
    if "47" in [t for _, _, t in rows[y]]:
        break
# print next rows after that header
for y in ys:
    if y <= 0:
        continue
    print(f"y={y}: {' '.join(t for _, _, t in sorted(rows[y]))}")
