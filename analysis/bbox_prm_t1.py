import re

WORDS = re.compile(
    r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" '
    r'yMax="([\d.]+)">([^<]*)</word>')

data = open(r"D:\x32\analysis\prm.xml", encoding="utf-8", errors="replace").read()
pages = re.findall(r"<page[^>]*>(.*?)</page>", data, re.S)
for pi, p in enumerate(pages):
    toks = [(float(a), float(b), float(c), float(d), t)
            for a, b, c, d, t in WORDS.findall(p)]
    rows = {}
    for x1, y1, x2, y2, t in toks:
        rows.setdefault(round(y1), []).append((x1, x2, t))
    for y, row in sorted(rows.items()):
        names = [t for _, _, t in row]
        if "DMI" in names and "DMM" in names:
            print(f"page {pi} y={y}: {' '.join(names)}")
            ys = sorted(rows)
            idx = ys.index(y)
            for yy in ys[max(0, idx - 6):idx + 30]:
                print(f"  y={yy}: {' '.join(t for _, _, t in sorted(rows[yy]))}")
            raise SystemExit
