import sys
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB, CS_MODE_LITTLE_ENDIAN

img = open(r"D:\x32\analysis\decrypted_413\binary\dcpapp.bin", "rb").read()
base = 0x80000000

start = int(sys.argv[1], 16)
end = int(sys.argv[2], 16)
mode = CS_MODE_THUMB if len(sys.argv) > 3 and sys.argv[3] == "thumb" else CS_MODE_ARM

md = Cs(CS_ARCH_ARM, mode | CS_MODE_LITTLE_ENDIAN)
md.detail = False
md.skipdata = True

code = img[start - base:end - base]
for insn in md.disasm(code, start):
    print(f"{insn.address:#010x}: {insn.bytes.hex():<8} {insn.mnemonic:<8} {insn.op_str}")
