#!/usr/bin/env python3
"""i.MX25 AVIC: vector-register reads must not clear level-held sources.

QEMU's imx_avic clears a source's pending bit when NIVECSR/FIVECSR is read
(an acknowledge shortcut). On the real AVIC the pending registers are the
live (level) interrupt sources ANDed with the enables; reading a vector
register only reports the highest-priority source and never deasserts it.
The shortcut drops interrupts from peripherals that hold their line (e.g.
the CSPI transfer-complete level used by the X32 FIQ streaming engine).
"""
import os
import pathlib
import sys

Q = pathlib.Path(os.environ.get("QEMU_DIR", "/root/qemu"))
p = Q / "hw/intc/imx_avic.c"
t = p.read_text()

old_nivec = """        if (irq >= 0) {
            imx_avic_set_irq(s, irq, 0);
            return irq << 16 | prio;
        }"""
new_nivec = """        if (irq >= 0) {
            /* X32: level sources stay pending until the device deasserts */
            return irq << 16 | prio;
        }"""
old_fivec = """        if (i < 64) {
            imx_avic_set_irq(opaque, i, 0);
            return i;
        }"""
new_fivec = """        if (i < 64) {
            /* X32: level sources stay pending until the device deasserts */
            return i;
        }"""

old_shift = "if (flags & (1UL << i)) {"
new_shift = "if (flags & (1ULL << i)) {"

changed = False
for old, new in ((old_nivec, new_nivec), (old_fivec, new_fivec)):
    if new in t:
        continue
    if old not in t:
        print("FATAL: AVIC pattern not found")
        sys.exit(1)
    t = t.replace(old, new, 1)
    changed = True
if old_shift in t:
    t = t.replace(old_shift, new_shift)
    changed = True
if changed:
    p.write_text(t)
    print("  hw/intc/imx_avic.c: patched (level-faithful vector reads)")
else:
    print("  hw/intc/imx_avic.c: already patched")
