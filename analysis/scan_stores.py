import struct
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
md.skipdata = True

stores = []
for insn in md.disasm(img, base):
    if insn.mnemonic in ("strb", "strh", "str") and "#0x10]" in insn.op_str:
        stores.append((insn.address, insn.mnemonic, insn.op_str))

print(f"{len(stores)} stores to #0x10")
fm_sites = []
pat = struct.pack("<I", 0x801A7B70)
i = 0
while True:
    j = img.find(pat, i)
    if j < 0:
        break
    fm_sites.append(base + j)
    i = j + 1

for addr, mn, op in stores:
    near = [s for s in fm_sites if abs(s - addr) < 0x1000]
    mark = " <-- FM literal nearby" if near else ""
    if near:
        print(f"{addr:#010x}: {mn} {op}{mark} ({[hex(x) for x in near]})")
