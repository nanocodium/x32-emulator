import collections

mix = open(r"D:\x32\analysis\decrypted_413\binary\mixdsp_image_48k_2",
           "rb").read()
fx = open(r"D:\x32\analysis\decrypted_413\binary\fxdsp_image_48k_2",
          "rb").read()
PERM = (0, 1, 3, 2, 4, 5)


def words(d, start, count):
    for i in range(count):
        w = d[start + i * 6: start + i * 6 + 6]
        yield int.from_bytes(bytes(w[p] for p in PERM), "little")


ws = [v for v in list(words(mix, 0x60C, 1937)) +
      list(words(fx, 0x60C, 820))
      if (v >> 45) & 7 in (1, 2, 4)]


def field(v, hi, lo):
    return (v >> lo) & ((1 << (hi - lo + 1)) - 1)


def analyze(name, op_hi, op_lo, rn, rx, ry):
    stats = collections.defaultdict(lambda: [0, 0, 0])
    for v in ws:
        op = field(v, op_hi, op_lo)
        n = field(v, rn[0], rn[1])
        x = field(v, rx[0], rx[1])
        y = field(v, ry[0], ry[1])
        s = stats[op]
        s[0] += 1
        s[1] += (n == x)
        s[2] += (n == y)
    top = sorted(stats.items(), key=lambda kv: -kv[1][0])[:6]
    print(f"\n{name}:")
    for op, (tot, nx, ny) in top:
        print(f"  op {op:03b} x{tot:4d}  RN==RX {nx / tot:5.1%}  "
              f"RN==RY {ny / tot:5.1%}")


analyze("H1 op22-16 RN15-12 RX11-8 RY7-4", 22, 16, (15, 12), (11, 8), (7, 4))
analyze("H2 op23-16 RN15-12 RX11-8 RY7-4", 23, 16, (15, 12), (11, 8), (7, 4))
analyze("H3 op22-16 RY15-12 RX11-8 RN7-4", 22, 16, (7, 4), (11, 8), (15, 12))
analyze("H4 op22-16 RN7-4 RX11-8 RY15-12", 22, 16, (7, 4), (11, 8), (15, 12))
