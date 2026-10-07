"""Map node-sync callers: enclosing funcs of queue-BL sites, their callers."""
import struct

data = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin','rb').read()
base = 0x80000000

def is_push_lr(v):
    return (v & 0xFFFFC000) == 0xE92D4000 and (v & 0x4000)

def func_start(containing_va):
    off = containing_va - base
    while off > 0:
        v = struct.unpack_from('<I', data, off)[0]
        if is_push_lr(v):
            return base + off
        off -= 4
    return None

def bl_callers(target):
    out = []
    for off in range(0, len(data)-4, 4):
        v = struct.unpack_from('<I', data, off)[0]
        if (v & 0xFF000000) == 0xEB000000:
            imm = v & 0xFFFFFF
            if imm & 0x800000: imm -= 0x1000000
            if base+off+8+imm*4 == target:
                out.append(base+off)
    return out

def data_refs(target, limit=30):
    needle = struct.pack('<I', target)
    idx, out = 0, []
    while True:
        idx = data.find(needle, idx)
        if idx < 0: break
        out.append(base+idx)
        idx += 4
        if len(out) >= limit: break
    return out

for site in (0x80036F2C, 0x80037660):
    fs = func_start(site)
    print('call site %08x in func %s' % (site, '%08x' % fs if fs else None))
    if fs:
        callers = bl_callers(fs)
        print('  direct BL callers (%d):' % len(callers))
        for c in callers[:20]: print('    BL %08x' % c)
        refs = data_refs(fs)
        print('  data refs to func start (%d):' % len(refs))
        for r in refs[:20]: print('    ref at %08x' % r)
