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


def dump(pages, needle):
    for pi, ws in enumerate(pages):
        if needle not in " ".join(w[4] for w in ws):
            continue
        print(f"--- page {pi} ({needle}) ---")
        rows = {}
        for x1, y1, x2, y2, t in ws:
            rows.setdefault(round(y1), []).append((x1, x2, t))
        ys = sorted(rows)
        for idx, y in enumerate(ys):
            toks = sorted(rows[y])
            if any(t == '47' for _, _, t in toks):
                cols = {int(t): (x1 + x2) / 2 for x1, x2, t in toks
                        if t.isdigit() and len(t) <= 2}
                if len(cols) < 20:
                    continue
                cx47 = cols[47]
                cx24 = cols[24]
                step = (cx24 - cx47) / 23
                print(f"  header y={y}")
                for y2 in ys[idx + 1:idx + 5]:
                    toks2 = sorted(rows[y2])
                    line = " ".join(t for _, _, t in toks2)
                    if not toks2 or '47' in [t for _, _, t in toks2]:
                        break
                    print(f"    y={y2}: {line}")
                    for x1, x2, t in toks2:
                        b = 47 - ((x1 + x2) / 2 - cx47) / step
                        print(f"      {t!r:12} bit {b:5.1f}")
                break
        return


p3 = load(r"D:\x32\analysis\instgrp3.xml")
dump(p3, "Type 14 Opcode")
dump(p3, "Type 17 Opcode")
p4 = load(r"D:\x32\analysis\instgrp4.xml")
dump(p4, "Type 18 Opcode")
