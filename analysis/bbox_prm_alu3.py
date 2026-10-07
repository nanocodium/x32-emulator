import re

WORDS = re.compile(
    r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" '
    r'yMax="([\d.]+)">([^<]*)</word>')

data = open(r"D:\x32\analysis\prm.xml", encoding="utf-8", errors="replace").read()
pages = re.findall(r"<page[^>]*>(.*?)</page>", data, re.S)
for pageno in (572, 574, 575):
    print(f"===== page {pageno} =====")
    p = pages[pageno]
    toks = [(float(a), float(b), float(c), float(d), t)
            for a, b, c, d, t in WORDS.findall(p)]
    rows = {}
    for x1, y1, x2, y2, t in toks:
        rows.setdefault(round(y1), []).append((x1, x2, t))
    for y in sorted(rows):
        line = " ".join(t for _, _, t in sorted(rows[y]))
        if line.strip():
            print(f"y={y}: {line}")
