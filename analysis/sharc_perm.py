import itertools

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2", "rb").read()
fx = open(r"D:\x32\analysis\decrypted_413\binary\fxdsp_image_48k_2", "rb").read()


def words(d, start, count, perm):
    out = []
    for i in range(count):
        b = [d[start + i * 6 + p] for p in perm]
        out.append(int.from_bytes(bytes(b), "little"))
    return out


def score(vals):
    # fraction of instructions whose top 3 bits select a compute-class opcode
    # (Type 1=001, Type 3=010, Type 4/5=011, Type 6a=100)
    good = 0
    for v in vals:
        top3 = (v >> 45) & 7
        if top3 in (1, 2, 3, 4):
            good += 1
    return good / max(1, len(vals))


results = []
for perm in itertools.permutations(range(6)):
    m = words(mix, 0x60C, 300, perm)
    f = words(fx, 0x60C, 300, perm)
    sm, sf = score(m), score(f)
    results.append((sm + sf, sm, sf, perm))

results.sort(reverse=True)
print("best permutations by combined compute-class fraction:")
for total, sm, sf, perm in results[:12]:
    print(f"  perm={perm}  mix={sm:.1%}  fx={sf:.1%}")
