def analyze(path, hdr_lines, target_lines):
    lines = open(path, encoding="utf-8", errors="replace").read().splitlines()
    for hl in hdr_lines:
        hdr = lines[hl]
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
        if not cols:
            print(f"header line {hl} empty")
            continue
        print(f"header line {hl}: {len(cols)} bit columns, "
              f"first {cols[0][0]} at char {cols[0][1]}, "
              f"last {cols[-1][0]} at char {cols[-1][2]}")
        for tl in target_lines:
            line = lines[tl]
            print(f"  row {tl}: {line!r}")
            i = 0
            while i < len(line):
                if line[i] != ' ':
                    j = i
                    while j < len(line) and line[j] != ' ':
                        j += 1
                    tok = line[i:j]
                    bits = [b for b, a, z in cols
                            if not (j - 1 < a or i > z)]
                    print(f"    {tok!r} chars {i}-{j - 1} -> bits "
                          f"{bits[0] if bits else '?'}-{bits[-1] if bits else '?'}")
                    i = j
                else:
                    i += 1
        print()


print("=== instgrp3 Type 14/17 ===")
analyze(r"D:\x32\analysis\instgrp3.txt", [120], [123])
print("=== instgrp3 Type 17 ===")
analyze(r"D:\x32\analysis\instgrp3.txt", [478], [481])
print("=== instgrp4 Type 18 ===")
analyze(r"D:\x32\analysis\instgrp4.txt", [130], [133])
