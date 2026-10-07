/*
 * Freescale eSDHC (Enhanced Secure Digital Host Controller) for i.MX25.
 *
 * The stock X32 firmware drives the internal SD card through the Freescale
 * eSDHC register interface, which differs from the generic SDHCI layout
 * (XFERTYP at 0x0C, PRSSTAT at 0x24, SYSCTL at 0x2C, IRQSTAT at 0x30 ...).
 * This device implements that interface on top of the QEMU SD bus.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_SD_FSL_ESDHC_H
#define HW_SD_FSL_ESDHC_H

#include "hw/sysbus.h"
#include "hw/sd/sd.h"

#define TYPE_FSL_ESDHC "fsl-esdhc"
OBJECT_DECLARE_SIMPLE_TYPE(FslEsdhcState, FSL_ESDHC)

struct FslEsdhcState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    SDBus sdbus;
    qemu_irq irq;

    uint32_t dsaddr;
    uint32_t blkattr;
    uint32_t cmdarg;
    uint32_t xfertyp;
    uint32_t cmdrsp[4];
    uint32_t proctl;
    uint32_t sysctl;
    uint32_t irqstat;
    uint32_t irqstaten;
    uint32_t irqsigen;
    uint32_t autoc12err;
    uint32_t hostcapblt;
    uint32_t wml;
    uint32_t fevt;
    uint32_t admaerr;
    uint32_t admasysaddr;

    uint8_t *blk;
    size_t blk_len;
    size_t blk_pos;
    uint32_t blk_size;
    uint32_t blocks_left;
    bool open_ended;
    bool data_active;
    bool data_from_card;
    bool auto_cmd12;
    uint32_t transfer_cmd;
};

#endif
