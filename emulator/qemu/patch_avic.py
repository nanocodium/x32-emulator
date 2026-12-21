#!/usr/bin/env python3
"""i.MX25 AVIC: level-faithful vector reads, separate INTFRC, NIDIS/FIDIS, 64-bit mask.

QEMU's imx_avic clears a source's pending bit when NIVECSR/FIVECSR is read
(an acknowledge shortcut). On the real AVIC the pending registers are the
live (level) interrupt sources OR'd with INTFRC and ANDed with the enables;
reading a vector register only reports the highest-priority source and never
deasserts it. The shortcut drops interrupts from peripherals that hold their
line (e.g. the CSPI transfer-complete level used by the X32 FIQ streaming engine).

Also fixes:
  - 32-bit `1UL << i` shift masking out IRQs 32..63 on 64-bit Windows/LLP64.
  - INTFRC writes overwriting hardware `pending` instead of a separate `force` mask.
  - `NIDIS`/`FIDIS` bits in INTCNTL and `NIMASK` priority filtering in NIVECSR.
"""
import os
import pathlib
import sys

Q = pathlib.Path(os.environ.get("QEMU_DIR", "/root/qemu"))

def replace_once(path, old, new, marker=None):
    p = Q / path
    t = p.read_text()
    if marker and marker in t:
        return False
    if new in t:
        return False
    if old not in t:
        print(f"FATAL: pattern not found in {path}:\n{old[:120]}")
        sys.exit(1)
    p.write_text(t.replace(old, new, 1))
    return True

changed = False

# Header: separate `force` mask for INTFRC
changed |= replace_once(
    "include/hw/intc/imx_avic.h",
    "    uint64_t pending;\n    uint64_t enabled;",
    "    uint64_t pending;\n    uint64_t force;\n    uint64_t enabled;",
)

# VMState: add `force` at v2 (backward compatible with v1)
changed |= replace_once(
    "hw/intc/imx_avic.c",
    """    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64(pending, IMXAVICState),
        VMSTATE_UINT64(enabled, IMXAVICState),""",
    """    .version_id = 2,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64(pending, IMXAVICState),
        VMSTATE_UINT64_V(force, IMXAVICState, 2),
        VMSTATE_UINT64(enabled, IMXAVICState),""",
)

# imx_avic_update: combine pending|force, honor FIDIS/NIDIS, 64-bit shift
changed |= replace_once(
    "hw/intc/imx_avic.c",
    """    uint64_t new = s->pending & s->enabled;
    uint64_t flags;

    flags = new & s->is_fiq;
    qemu_set_irq(s->fiq, !!flags);

    flags = new & ~s->is_fiq;
    if (!flags || (s->intmask == 0x1f)) {
        qemu_set_irq(s->irq, !!flags);
        return;
    }

    /*
     * Take interrupt if there's a pending interrupt with
     * priority higher than the value of intmask
     */
    for (i = 0; i < IMX_AVIC_NUM_IRQS; i++) {
        if (flags & (1UL << i)) {
            if (imx_avic_prio(s, i) > s->intmask) {
                qemu_set_irq(s->irq, 1);
                return;
            }
        }
    }
    qemu_set_irq(s->irq, 0);""",
    """    uint64_t new = (s->pending | s->force) & s->enabled;
    uint64_t flags;

    flags = (s->intcntl & FIDIS) ? 0 : (new & s->is_fiq);
    qemu_set_irq(s->fiq, !!flags);

    flags = (s->intcntl & NIDIS) ? 0 : (new & ~s->is_fiq);
    if (!flags || (s->intmask == 0x1f)) {
        qemu_set_irq(s->irq, !!flags);
        return;
    }

    /*
     * Take interrupt if there's a pending interrupt with
     * priority higher than the value of intmask
     */
    for (i = 0; i < IMX_AVIC_NUM_IRQS; i++) {
        if (flags & (1ULL << i)) {
            if (imx_avic_prio(s, i) > s->intmask) {
                qemu_set_irq(s->irq, 1);
                return;
            }
        }
    }
    qemu_set_irq(s->irq, 0);""",
)

# Handle already-patched `1ULL << i` from earlier patch_avic.py runs
changed |= replace_once(
    "hw/intc/imx_avic.c",
    """    uint64_t new = s->pending & s->enabled;
    uint64_t flags;

    flags = new & s->is_fiq;
    qemu_set_irq(s->fiq, !!flags);

    flags = new & ~s->is_fiq;""",
    """    uint64_t new = (s->pending | s->force) & s->enabled;
    uint64_t flags;

    flags = (s->intcntl & FIDIS) ? 0 : (new & s->is_fiq);
    qemu_set_irq(s->fiq, !!flags);

    flags = (s->intcntl & NIDIS) ? 0 : (new & ~s->is_fiq);""",
)

# NIVECSR: include force, honor NIDIS & intmask, level-faithful read
p = Q / "hw/intc/imx_avic.c"
t = p.read_text()
old_nivec_1 = """        uint64_t flags = s->pending & s->enabled & ~s->is_fiq;
        int i;
        int prio = -1;
        int irq = -1;
        for (i = 63; i >= 0; --i) {
            if (flags & (1ULL<<i)) {
                int irq_prio = imx_avic_prio(s, i);
                if (irq_prio > prio) {
                    irq = i;
                    prio = irq_prio;
                }
            }
        }
        if (irq >= 0) {
            imx_avic_set_irq(s, irq, 0);
            return irq << 16 | prio;
        }"""
old_nivec_2 = old_nivec_1.replace("imx_avic_set_irq(s, irq, 0);",
                                  "/* X32: level sources stay pending until the device deasserts */")
new_nivec = """        uint64_t flags = (s->intcntl & NIDIS)
                             ? 0
                             : ((s->pending | s->force) & s->enabled & ~s->is_fiq);
        int i;
        int prio = -1;
        int irq = -1;
        for (i = 63; i >= 0; --i) {
            if (flags & (1ULL << i)) {
                int irq_prio = imx_avic_prio(s, i);
                if (s->intmask != 0x1f && irq_prio <= (int)s->intmask) {
                    continue;
                }
                if (irq_prio > prio) {
                    irq = i;
                    prio = irq_prio;
                }
            }
        }
        if (irq >= 0) {
            /* X32: level sources stay pending until the device deasserts */
            return irq << 16 | prio;
        }"""
if new_nivec not in t:
    if old_nivec_1 in t:
        t = t.replace(old_nivec_1, new_nivec, 1)
        changed = True
    elif old_nivec_2 in t:
        t = t.replace(old_nivec_2, new_nivec, 1)
        changed = True
    else:
        print("FATAL: NIVECSR pattern not found")
        sys.exit(1)

old_fivec_1 = """        uint64_t flags = s->pending & s->enabled & s->is_fiq;
        int i = ctz64(flags);
        if (i < 64) {
            imx_avic_set_irq(opaque, i, 0);
            return i;
        }"""
old_fivec_2 = old_fivec_1.replace("imx_avic_set_irq(opaque, i, 0);",
                                  "/* X32: level sources stay pending until the device deasserts */")
new_fivec = """        uint64_t flags = (s->intcntl & FIDIS)
                             ? 0
                             : ((s->pending | s->force) & s->enabled & s->is_fiq);
        int i = ctz64(flags);
        if (i < 64) {
            /* X32: level sources stay pending until the device deasserts */
            return i;
        }"""
if new_fivec not in t:
    if old_fivec_1 in t:
        t = t.replace(old_fivec_1, new_fivec, 1)
        changed = True
    elif old_fivec_2 in t:
        t = t.replace(old_fivec_2, new_fivec, 1)
        changed = True
    else:
        print("FATAL: FIVECSR pattern not found")
        sys.exit(1)

p.write_text(t)

# INTFRC read/write, NIPND/FIPND read, reset
changed |= replace_once(
    "hw/intc/imx_avic.c",
    """    case 20:/* Interrupt Force Register high */
    case 21:/* Interrupt Force Register low */
        return 0;

    case 22:/* Normal Interrupt Pending Register High */
        return (s->pending & s->enabled & ~s->is_fiq) >> 32;

    case 23:/* Normal Interrupt Pending Register Low */
        return (s->pending & s->enabled & ~s->is_fiq) & 0xffffffffULL;

    case 24: /* Fast Interrupt Pending Register High  */
        return (s->pending & s->enabled & s->is_fiq) >> 32;

    case 25: /* Fast Interrupt Pending Register Low  */
        return (s->pending & s->enabled & s->is_fiq) & 0xffffffffULL;""",
    """    case 20:/* Interrupt Force Register high */
        return s->force >> 32;

    case 21:/* Interrupt Force Register low */
        return s->force & 0xffffffffULL;

    case 22:/* Normal Interrupt Pending Register High */
        return ((s->pending | s->force) & s->enabled & ~s->is_fiq) >> 32;

    case 23:/* Normal Interrupt Pending Register Low */
        return ((s->pending | s->force) & s->enabled & ~s->is_fiq) & 0xffffffffULL;

    case 24: /* Fast Interrupt Pending Register High  */
        return ((s->pending | s->force) & s->enabled & s->is_fiq) >> 32;

    case 25: /* Fast Interrupt Pending Register Low  */
        return ((s->pending | s->force) & s->enabled & s->is_fiq) & 0xffffffffULL;""",
)

changed |= replace_once(
    "hw/intc/imx_avic.c",
    """    case 20:/* Interrupt Force Register high */
        s->pending = (s->pending & 0xffffffffULL) | (val << 32);
        break;

    case 21:/* Interrupt Force Register low */
        s->pending = (s->pending & 0xffffffff00000000ULL) | val;
        break;""",
    """    case 20:/* Interrupt Force Register high */
        s->force = (s->force & 0xffffffffULL) | (val << 32);
        break;

    case 21:/* Interrupt Force Register low */
        s->force = (s->force & 0xffffffff00000000ULL) | val;
        break;""",
)

changed |= replace_once(
    "hw/intc/imx_avic.c",
    "    s->pending = 0;\n    s->enabled = 0;",
    "    s->pending = 0;\n    s->force = 0;\n    s->enabled = 0;",
)

# Catch any remaining 1UL << i
p = Q / "hw/intc/imx_avic.c"
t = p.read_text()
if "if (flags & (1UL << i)) {" in t:
    p.write_text(t.replace("if (flags & (1UL << i)) {", "if (flags & (1ULL << i)) {"))
    changed = True

print("  hw/intc/imx_avic.c: " + ("patched (level-faithful + INTFRC/NIDIS/FIDIS/intmask)" if changed else "already patched"))
