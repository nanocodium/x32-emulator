import struct
import collections
exec(open(r"D:\x32\analysis\align_score.py").read().split("ALU = ")[0])

ws = code_words(r"D:\x32\analysis\openx32\dsp1.ldr")
sel = [v for v in ws if (v >> 45) & 7 in (1, 2)
       and ((v >> 20) & 7) == 3 and ((v >> 12) & 0xFF) == 0x60]
print(len(sel), "words")
for v in sel[:12]:
    c = v & 0x7FFFFF
    print(f"{v:012x} type={(v >> 45) & 7}  b22-0={c:023b}")
# which bits of the 23-bit field vary?
orv = 0
andv = 0x7FFFFF
for v in sel:
    orv |= v & 0x7FFFFF
    andv &= v & 0x7FFFFF
print("always1:", f"{andv:023b}")
print("ever1:  ", f"{orv:023b}")
types = collections.Counter((v >> 45) & 7 for v in sel)
print("types:", dict(types))
