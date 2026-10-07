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


def dump(pages, needle, nrows=6):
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
            if any(t == '47' for _, _, t in toks) and \
               any(t == '24' for _, _, t in toks):
                cols = {int(t): (x1 + x2) / 2 for x1, x2, t in toks
                        if t.isdigit()}
                # rebuild a clean 47..24 grid using only tokens in sequence
                pts = sorted(cols.items(), key=lambda kv: kv[1])
                print(f"  header y={y}: " +
                      " ".join(f"{b}" for b, _ in pts))
                cx47 = cols.get(47)
                cx24 = cols.get(24)
                if cx47 is None or cx24 is None:
                    break
                step = (cx24 - cx47) / 23
                for y2 in ys[idx + 1:idx + 1 + nrows]:
                    toks2 = sorted(rows[y2])
                    if not toks2:
                        continue
                    if any(t == '47' for _, _, t in toks2):
                        break
                    line = " ".join(t for _, _, t in toks2)
                    print(f"    y={y2}: {line}")
                    for x1, x2, t in toks2:
                        b = 47 - ((x1 + x2) / 2 - cx47) / step
                        print(f"      {t!r:12} bit {b:6.1f}")
                break
        return


p1 = load(r"D:\x32\analysis\instgrp1.xml")
dump(p1, "Type 1 Opcode")
print()
dump(p1, "Type 3 Opcode")
