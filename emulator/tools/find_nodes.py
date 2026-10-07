import struct
import sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
ram = open(r"D:\x32\emulator\run4\ram.bin", "rb").read()
RAM_BASE = 0x80300000

def va_to_off(va):
    return va - RAM_BASE

def find_str_va(text):
    pat = text.encode()
    i = ram.find(pat)
    while i >= 0:
        # plausible name string: preceded/followed by structure, accept first
        return RAM_BASE + i
    return None

for target in ("/-urec/errorcode", "/-urec/errormessage", "/-stat/urec/state",
               "/-urec/sd1state", "/-urec/sd2state"):
    sva = find_str_va(target)
    print(f"== {target} @ {sva and hex(sva)} ==")
    if not sva:
        continue
    pat = struct.pack("<I", sva)
    refs = []
    st = 0
    while True:
        j = ram.find(pat, st)
        if j < 0:
            break
        refs.append(RAM_BASE + j)
        st = j + 1
    print("  pointer refs:", [hex(r) for r in refs[:8]])
    for r in refs[:4]:
        off = va_to_off(r)
        ctx = ram[off - 16:off + 48]
        print(f"  node candidate @ {r:#x}: {ctx.hex(' ')}")
        vals = struct.unpack_from("<8I", ram, off - 16)
        print("    words:", [hex(v) for v in vals])
