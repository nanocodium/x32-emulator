import itertools

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()
fx = open(r"D:\x32\analysis\decrypted_413\binary\fxdsp_image_48k_2", "rb").read()


def load_words(d, start, count, perm):
    out = []
    for i in range(count):
        b = [d[start + i * 6 + p] for p in perm]
        out.append(int.from_bytes(bytes(b), "little"))
    return out


def decode_type(v):
    top3 = (v >> 45) & 7
    if top3 == 0:
        sub = (v >> 40) & 0x1F
        return f"T{sub}"
    return f"top{top3}"


def branch_score(vals, base):
    # count words that look like direct jump/call (000 00110/00111) and whose
    # relative target lands inside the plausible PM range 0x90000-0xE2000
    hits = 0
    total = 0
    for i, v in enumerate(vals):
        if (v >> 40) & 0xFF in (0x06, 0x07):
            total += 1
            rel = v & 0xFFFFFF
            if rel & 0x800000:
                rel -= 0x1000000
            for tgt in (base + i + rel, base + i + 1 + rel):
                if 0x90000 <= tgt < 0xE2000 or 0x80000 <= tgt < 0x80200:
                    hits += 1
                    break
    return total, hits


base = 0x90100
results = []
for perm in itertools.permutations(range(6)):
    mvals = load_words(mix, 0x60C, 1937, perm)
    fvals = load_words(fx, 0x60C, 300, perm)
    tm, hm = branch_score(mvals, base)
    tf, hf = branch_score(fvals, base)
    if tm + tf == 0:
        continue
    results.append(((hm / tm if tm else 0) + (hf / tf if tf else 0),
                    hm, tm, hf, tf, perm))

results.sort(reverse=True)
print("best by direct-branch target plausibility:")
shown = set()
for total, hm, tm, hf, tf, perm in results[:20]:
    key = (hm, tm, hf, tf)
    if key in shown:
        continue
    shown.add(key)
    print(f"  perm={perm}  mix {hm}/{tm}  fx {hf}/{tf}")
