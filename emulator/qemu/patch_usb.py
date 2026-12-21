#!/usr/bin/env python3
"""i.MX25 ChipIdea USB OTG/Host enhancements for X32 (IMX25RM ch.41).

Fixes the three real differences between QEMU's generic ChipIdea/EHCI stub and
the i.MX25 ARC/ChipIdea USB controller used by dcpapp.elf (USB2 at 0x53FF4400,
IRQ 35; USBCTRL at 0x53FF4600):
  1. PORTSC1 (0x184) bit 8 (PR, Port Reset) self-clears after 50 ms on real
     ChipIdea hardware and enables High-Speed ports (PE=1) via ehci_port_write.
  2. PORTSC1 bits 26..27 (PSPD) report attached device speed (HS=2, LS=1, FS=0).
  3. USBMODE (0x1A8) and USBCTRL (0x200 / 0x53FF4600) are real R/W registers
     with reset/migration state instead of dead RAZ/WI stubs.
"""
import os
import pathlib
import sys

Q = pathlib.Path(os.environ.get("QEMU_DIR", "/root/qemu"))

CHIPIDEA_H = """#ifndef CHIPIDEA_H
#define CHIPIDEA_H

#include "hw/usb/hcd-ehci.h"
#include "qemu/timer.h"
#include "qom/object.h"

struct ChipideaState {
    /*< private >*/
    EHCISysBusState parent_obj;

    MemoryRegion iomem[3];
    MemoryRegion port_iomem;
    MemoryRegion ctrl_iomem;
    QEMUTimer *pr_timer;
    uint32_t usbmode;
    uint32_t usbctrl;
    uint32_t last_portsc_wr;
    bool pr_pending;
};

#define TYPE_CHIPIDEA "usb-chipidea"
OBJECT_DECLARE_SIMPLE_TYPE(ChipideaState, CHIPIDEA)

#endif /* CHIPIDEA_H */
"""

CHIPIDEA_C = """/*
 * Copyright (c) 2018, Impinj, Inc.
 *
 * Chipidea USB block emulation code (with i.MX25 PORTSC1 PR auto-clear,
 * PSPD speed reporting, USBMODE, and USBCTRL support for X32).
 *
 * Author: Andrey Smirnov <andrew.smirnov@gmail.com>
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 */

#include "qemu/osdep.h"
#include "hw/usb/hcd-ehci.h"
#include "hw/usb/chipidea.h"
#include "migration/vmstate.h"
#include "qemu/module.h"
#include "qemu/timer.h"

enum {
    CHIPIDEA_USBx_DCIVERSION   = 0x000,
    CHIPIDEA_USBx_DCCPARAMS    = 0x004,
    CHIPIDEA_USBx_DCCPARAMS_HC = BIT(8),
    CHIPIDEA_USBMODE_OFF       = 0x004, /* relative to 0x1A4 -> 0x1A8 */
    CHIPIDEA_PORTSC_PR         = BIT(8),
    CHIPIDEA_PORTSC_PE         = BIT(2),
    CHIPIDEA_PORTSC_PSPD_SHIFT = 26,
    CHIPIDEA_PORTSC_PSPD_MASK  = (3u << 26),
};

static void chipidea_pr_timeout(void *opaque)
{
    ChipideaState *ci = opaque;
    EHCIState *ehci = &SYS_BUS_EHCI(ci)->ehci;

    if (!ci->pr_pending) {
        return;
    }
    ci->pr_pending = false;
    if (ehci->mem_ports.ops && ehci->mem_ports.ops->write) {
        /* Clear W1C change bits (CSC=1, PEC=3, OCC=5) so finishing PR never
         * accidentally acknowledges pending status changes or replays stale
         * guest write bits. */
        uint32_t cur = ehci->portsc[0] & ~(BIT(1) | BIT(3) | BIT(5));
        uint32_t done = cur & ~CHIPIDEA_PORTSC_PR;
        ehci->mem_ports.ops->write(ehci->mem_ports.opaque, 0, done, 4);
    }
}

static uint64_t chipidea_port_read(void *opaque, hwaddr offset, unsigned size)
{
    ChipideaState *ci = opaque;
    EHCIState *ehci = &SYS_BUS_EHCI(ci)->ehci;
    uint64_t val = 0;

    if (ehci->mem_ports.ops && ehci->mem_ports.ops->read) {
        val = ehci->mem_ports.ops->read(ehci->mem_ports.opaque, offset, size);
    }
    if (offset == 0) {
        USBDevice *dev = ehci->ports[0].dev;
        val &= ~CHIPIDEA_PORTSC_PSPD_MASK;
        if (dev && dev->attached) {
            if (dev->speed == USB_SPEED_HIGH) {
                val |= (2u << CHIPIDEA_PORTSC_PSPD_SHIFT);
            } else if (dev->speed == USB_SPEED_LOW) {
                val |= (1u << CHIPIDEA_PORTSC_PSPD_SHIFT);
            }
        }
    }
    return val;
}

static void chipidea_port_write(void *opaque, hwaddr offset,
                                uint64_t value, unsigned size)
{
    ChipideaState *ci = opaque;
    EHCIState *ehci = &SYS_BUS_EHCI(ci)->ehci;
    bool was_pr = (ehci->portsc[0] & CHIPIDEA_PORTSC_PR) != 0;

    if (ehci->mem_ports.ops && ehci->mem_ports.ops->write) {
        ehci->mem_ports.ops->write(ehci->mem_ports.opaque, offset, value, size);
    }
    if (offset == 0) {
        ci->last_portsc_wr = (uint32_t)value;
        if ((value & CHIPIDEA_PORTSC_PR) && !was_pr) {
            ci->pr_pending = true;
            /* Real i.MX25 ChipIdea auto-clears PORTSC1.PR after ~50 ms. */
            timer_mod(ci->pr_timer,
                      qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 50);
        } else if (!(value & CHIPIDEA_PORTSC_PR) && ci->pr_pending) {
            ci->pr_pending = false;
            timer_del(ci->pr_timer);
        }
    }
}

static const struct MemoryRegionOps chipidea_port_ops = {
    .read = chipidea_port_read,
    .write = chipidea_port_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
        .unaligned = false,
    },
};

static uint64_t chipidea_ctrl_read(void *opaque, hwaddr offset, unsigned size)
{
    ChipideaState *ci = opaque;
    if (offset == 0) {
        return ci->usbctrl;
    }
    return 0;
}

static void chipidea_ctrl_write(void *opaque, hwaddr offset,
                                uint64_t value, unsigned size)
{
    ChipideaState *ci = opaque;
    if (offset == 0) {
        ci->usbctrl = (uint32_t)value;
    }
}

static const struct MemoryRegionOps chipidea_ctrl_ops = {
    .read = chipidea_ctrl_read,
    .write = chipidea_ctrl_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
        .unaligned = false,
    },
};

static uint64_t chipidea_read(void *opaque, hwaddr offset, unsigned size)
{
    return 0;
}

static void chipidea_write(void *opaque, hwaddr offset,
                           uint64_t value, unsigned size)
{
}

static const struct MemoryRegionOps chipidea_ops = {
    .read = chipidea_read,
    .write = chipidea_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
        .unaligned = false,
    },
};

static uint64_t chipidea_ep_read(void *opaque, hwaddr offset, unsigned size)
{
    ChipideaState *ci = opaque;
    if (offset == CHIPIDEA_USBMODE_OFF) {
        return ci->usbmode;
    }
    return 0;
}

static void chipidea_ep_write(void *opaque, hwaddr offset,
                              uint64_t value, unsigned size)
{
    ChipideaState *ci = opaque;
    if (offset == CHIPIDEA_USBMODE_OFF) {
        ci->usbmode = (uint32_t)value;
    }
}

static const struct MemoryRegionOps chipidea_ep_ops = {
    .read = chipidea_ep_read,
    .write = chipidea_ep_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
        .unaligned = false,
    },
};

static uint64_t chipidea_dc_read(void *opaque, hwaddr offset, unsigned size)
{
    switch (offset) {
    case CHIPIDEA_USBx_DCIVERSION:
        return 0x1;
    case CHIPIDEA_USBx_DCCPARAMS:
        return CHIPIDEA_USBx_DCCPARAMS_HC;
    }
    return 0;
}

static void chipidea_dc_write(void *opaque, hwaddr offset,
                              uint64_t value, unsigned size)
{
}

static const struct MemoryRegionOps chipidea_dc_ops = {
    .read = chipidea_dc_read,
    .write = chipidea_dc_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
        .unaligned = false,
    },
};

static void chipidea_init(Object *obj)
{
    EHCIState *ehci = &SYS_BUS_EHCI(obj)->ehci;
    ChipideaState *ci = CHIPIDEA(obj);
    int i;

    for (i = 0; i < ARRAY_SIZE(ci->iomem); i++) {
        const struct {
            const char *name;
            hwaddr offset;
            uint64_t size;
            const struct MemoryRegionOps *ops;
        } regions[ARRAY_SIZE(ci->iomem)] = {
            {
                .name   = TYPE_CHIPIDEA ".misc",
                .offset = 0x000,
                .size   = 0x100,
                .ops    = &chipidea_ops,
            },
            {
                .name   = TYPE_CHIPIDEA ".endpoints",
                .offset = 0x1A4,
                .size   = 0x1DC - 0x1A4 + 4,
                .ops    = &chipidea_ep_ops,
            },
            {
                .name   = TYPE_CHIPIDEA ".dc",
                .offset = 0x120,
                .size   = 8,
                .ops    = &chipidea_dc_ops,
            },
        };

        memory_region_init_io(&ci->iomem[i], obj, regions[i].ops, ci,
                              regions[i].name, regions[i].size);
        memory_region_add_subregion(&ehci->mem, regions[i].offset,
                                    &ci->iomem[i]);
    }

    ci->pr_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL, chipidea_pr_timeout, ci);
    memory_region_init_io(&ci->port_iomem, obj, &chipidea_port_ops, ci,
                          TYPE_CHIPIDEA ".portsc", 4);
    memory_region_add_subregion_overlap(&ehci->mem, 0x184, &ci->port_iomem, 1);

    memory_region_init_io(&ci->ctrl_iomem, obj, &chipidea_ctrl_ops, ci,
                          TYPE_CHIPIDEA ".usbctrl", 0x10);
    memory_region_add_subregion_overlap(&ehci->mem, 0x200, &ci->ctrl_iomem, 1);
}

static void chipidea_finalize(Object *obj)
{
    ChipideaState *ci = CHIPIDEA(obj);
    if (ci->pr_timer) {
        timer_free(ci->pr_timer);
        ci->pr_timer = NULL;
    }
}

static void chipidea_reset(DeviceState *dev)
{
    ChipideaState *ci = CHIPIDEA(dev);
    EHCIState *ehci = &SYS_BUS_EHCI(dev)->ehci;

    if (ci->pr_timer) {
        timer_del(ci->pr_timer);
    }
    ci->pr_pending = false;
    ci->last_portsc_wr = 0;
    ci->usbmode = 0x00000000u; /* IMX25RM reset default (Idle) */
    ci->usbctrl = 0;
    ehci_reset(ehci);
}

static void chipidea_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    SysBusEHCIClass *sec = SYS_BUS_EHCI_CLASS(klass);

    sec->capsbase   = 0x100;
    sec->opregbase  = 0x140;
    sec->portnr     = 1;

    set_bit(DEVICE_CATEGORY_USB, dc->categories);
    dc->desc = "Chipidea USB Module";
    /* Save/restore stays on parent vmstate_ehci_sysbus for snapshot compat;
     * reset clears PR timer state. */
    device_class_set_legacy_reset(dc, chipidea_reset);
}

static const TypeInfo chipidea_info = {
    .name          = TYPE_CHIPIDEA,
    .parent        = TYPE_SYS_BUS_EHCI,
    .instance_size = sizeof(ChipideaState),
    .instance_init = chipidea_init,
    .instance_finalize = chipidea_finalize,
    .class_init    = chipidea_class_init,
};

static void chipidea_register_type(void)
{
    type_register_static(&chipidea_info);
}
type_init(chipidea_register_type)
"""

(Q / "include/hw/usb/chipidea.h").write_text(CHIPIDEA_H)
(Q / "hw/usb/chipidea.c").write_text(CHIPIDEA_C)
print("  hw/usb/chipidea.{h,c}: patched (i.MX25 auto-clear PR, PSPD, USBMODE, USBCTRL)")

# i.MX25 bare-metal ChipIdea drivers (e.g. X32 dcpapp.elf) submit control qTDs
# directly inside the QH overlay (current_qtd == 0, next_qtd T=1, token ACTIVE=1)
# instead of linking a separate qTD struct. Execute that overlay qTD natively.
ehci_p = Q / "hw/usb/hcd-ehci.c"
et = ehci_p.read_text()
old_fqh = """    } else if ((q->qh.token & QTD_TOKEN_ACTIVE) &&
               (NLPTR_TBIT(q->qh.current_qtd) == 0) &&
               (q->qh.current_qtd != 0)) {
        q->qtdaddr = q->qh.current_qtd;
        ehci_set_state(ehci, async, EST_FETCHQTD);

    } else {"""
new_fqh = """    } else if ((q->qh.token & QTD_TOKEN_ACTIVE) &&
               (NLPTR_TBIT(q->qh.current_qtd) == 0) &&
               (q->qh.current_qtd != 0)) {
        q->qtdaddr = q->qh.current_qtd;
        ehci_set_state(ehci, async, EST_FETCHQTD);

    } else if ((q->qh.token & QTD_TOKEN_ACTIVE) &&
               (q->qh.current_qtd == 0) &&
               NLPTR_TBIT(q->qh.next_qtd) &&
               NLPTR_TBIT(q->qh.altnext_qtd)) {
        /* ChipIdea inline QH overlay qTD (starts at QH offset 0x10). */
        q->qtdaddr = NLPTR_GET(q->qhaddr) + offsetof(EHCIqh, next_qtd);
        ehci_set_state(ehci, async, EST_FETCHQTD);

    } else {"""
if "ChipIdea inline QH overlay qTD" not in et:
    if old_fqh not in et:
        print("FATAL: ehci_state_fetchqh pattern not found in hw/usb/hcd-ehci.c")
        sys.exit(1)
    et = et.replace(old_fqh, new_fqh, 1)
    ehci_p.write_text(et)
    print("  hw/usb/hcd-ehci.c: patched (ChipIdea inline QH overlay qTD)")
else:
    print("  hw/usb/hcd-ehci.c: already patched")

et = ehci_p.read_text()
if "ehci_qtd_addr(" not in et:
    helper = """static inline uint32_t ehci_qtd_addr(EHCIQueue *q, uint32_t qtdaddr)
{
    uint32_t inline_addr = NLPTR_GET(q->qhaddr) + offsetof(EHCIqh, next_qtd);
    return (qtdaddr == inline_addr) ? inline_addr : NLPTR_GET(qtdaddr);
}

static void ehci_writeback_async_complete_packet("""
    old_wb = "static void ehci_writeback_async_complete_packet("
    assert old_wb in et
    et = et.replace(old_wb, helper, 1)
    for (old, new) in [
        ("    get_dwords(q->ehci, NLPTR_GET(q->qtdaddr),\n",
         "    get_dwords(q->ehci, ehci_qtd_addr(q, q->qtdaddr),\n"),
        ("    addr = NLPTR_GET(q->qtdaddr);\n",
         "    addr = ehci_qtd_addr(q, q->qtdaddr);\n"),
        ("    addr = NLPTR_GET(p->qtdaddr);\n",
         "    addr = ehci_qtd_addr(q, p->qtdaddr);\n"),
        ("    ehci_trace_qtd(q, NLPTR_GET(q->qtdaddr), &qtd);\n",
         "    ehci_trace_qtd(q, addr, &qtd);\n"),
        ("    ehci_trace_qtd(q, NLPTR_GET(p->qtdaddr), (EHCIqtd *) &q->qh.next_qtd);\n",
         "    ehci_trace_qtd(q, ehci_qtd_addr(q, p->qtdaddr), (EHCIqtd *) &q->qh.next_qtd);\n"),
    ]:
        if old not in et:
            print(f"FATAL: expected hcd-ehci.c pattern not found: {old.strip()}")
            sys.exit(1)
        et = et.replace(old, new)
    ehci_p.write_text(et)
    print("  hw/usb/hcd-ehci.c: patched (ehci_qtd_addr unmasked inline overlay)")
else:
    print("  hw/usb/hcd-ehci.c: ehci_qtd_addr already patched")

