import re

WORDS = re.compile(
    r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" '
    r'yMax="([\d.]+)">([^<]*)</word>')


def load(path):
    pages = []
    for m in re.finditer(
            r'<page width="([\d.]+)" height="([\d.]+)">(.*?)</page>',
            open(path, encoding="utf-8").read(), re.S):
        pages.append([(float(a), float(b), float(c), float(d), t)
                      for a, b, c, d, t in WORDS.findall(m.group(3))])
    return pages


pages = load(r"D:\x32\analysis\summary.xml")
for pi, ws in enumerate(pages):
    text = " ".join(w[4] for w in ws)
    if "Type 1:" not in text or "DREG" not in text:
        continue
    if "COMPUTE" not in text:
        continue
    rows = {}
    for x1, y1, x2, y2, t in ws:
        rows.setdefault(round(y1), []).append((x1, x2, t))
    ys = sorted(rows)
    # find header rows containing '26' and '0'
    for idx, y in enumerate(ys):
        toks = sorted(rows[y])
        nums = [t for _, _, t in toks if t.isdigit()]
        if '26' in nums and '0' in nums and len(nums) > 20:
            print(f"--- page {pi} header y={y}: {' '.join(nums[:30])}")
            cols = {int(t): (x1 + x2) / 2 for x1, x2, t in toks
                    if t.isdigit()}
            cx26, cx0 = cols[26], cols[0]
            step = (cx0 - cx26) / 26
            for y2 in ys[idx + 1:idx + 12]:
                toks2 = sorted(rows[y2])
                if not toks2:
                    continue
                line = " ".join(t for _, _, t in toks2)
                if any(t.isdigit() for _, _, t in toks2):
                    break
                print(f"   y={y2}: {line}")
                for x1, x2, t in toks2:
                    b = 26 - ((x1 + x2) / 2 - cx26) / step
                    print(f"     {t!r:14} bits {b:.1f}")
            break
    break
