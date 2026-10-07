import re
import subprocess
import collections

for member, poll in (("mixdsp_image_48k_2", 0x902AD), ("fxdsp_image_48k_2", 0x900F5)):
    p = subprocess.Popen(
        ["wsl", "-u", "root", "-e", "/mnt/d/x32/emulator/build/x32emu",
         "dsp-run", "/mnt/d/x32/firmware/X32_Firmware_4.13.update",
         "--member", f"binary/{member}", "--steps", "60000000", "--irq", "17",
         "--irq-at", "30000000", "--trace", "--trace-from", "30000000"],
        stdout=subprocess.PIPE, text=True)
    steps = 0
    calls = collections.Counter()
    writes = collections.Counter()
    reads = collections.Counter()
    started = False
    for line in p.stdout:
        if ">>> interrupt" in line:
            started = True
            continue
        if not started:
            continue
        s = line.strip()
        if len(s) < 8 or s[6] != ":":
            continue
        pc = int(s[:6], 16)
        steps += 1
        if steps > 10 and pc == poll:
            break
        m = re.search(r"-> ([0-9a-f]{6}) .*b=1 .* taken", s)
        if m:
            calls[m.group(1)] += 1
        for m in re.finditer(r"(DM|PM)\((?:I\d+,M\d+|0x)?([0-9a-f]{6,8})?", s):
            pass
        m = re.search(r"DM = \S+ \(0x([0-9a-f]+)\)", s)
        if m:
            writes[int(m.group(1), 16) >> 12] += 1
        m = re.search(r"= DM\(0x([0-9a-f]+)\)", s)
        if m:
            reads[int(m.group(1), 16) >> 12] += 1
    p.kill()
    print(f"== {member}: one P6I block = {steps} instructions")
    print("   calls:", dict(calls.most_common(12)))
    print("   direct DM writes by 4K page:", {hex(k << 12): v for k, v in writes.most_common(8)})
    print("   direct DM reads  by 4K page:", {hex(k << 12): v for k, v in reads.most_common(8)})
