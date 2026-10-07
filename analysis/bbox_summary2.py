import re

WORDS = re.compile(
    r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" '
    r'yMax="([\d.]+)">([^<]*)</word>')

data = open(r"D:\x32\analysis\summary.xml", encoding="utf-8").read()
pages = re.findall(r"<page[^>]*>(.*?)</page>", data, re.S)

for pi in (34, 36):
    ws = [(float(a), float(b), float(c), float(d), t)
          for a, b, c, d, t in WORDS.findall(pages[pi])]
    rows = {}
    for x1, y1, x2, y2, t in ws:
        rows.setdefault(round(y1), []).append((x1, x2, t))
    ys = sorted(rows)
    print(f"===== page {pi} =====")
    for idx, y in enumerate(ys):
        toks = sorted(rows[y])
        nums = [t for _, _, t in toks if t.isdigit()]
        if "26" in nums and "0" in nums and len(nums) > 20:
            cols = {int(t): (x1 + x2) / 2 for x1, x2, t in toks
                    if t.isdigit()}
            cx26, cx0 = cols[26], cols[0]
            step = (cx0 - cx26) / 26
            print(f"header y={y}")
            for y2 in ys[idx + 1:idx + 10]:
                toks2 = sorted(rows[y2])
                if not toks2:
                    continue
                if any(t.isdigit() for _, _, t in toks2):
                    break
                line = " ".join(t for _, _, t in toks2)
                print(f"  y={y2}: {line}")
                for x1, x2, t in toks2:
                    b = 26 - ((x1 + x2) / 2 - cx26) / step
                    print(f"    {t!r:14} bits {b:5.1f}")
