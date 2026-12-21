/*
 * Freescale i.MX25 CSPI (Configurable SPI) controller.
 *
 * Register semantics derived from the stock X32 firmware usage and the
 * i.MX25/i.MX35 CSPI behaviour:
 *   0x00 RXDATA   read the next received word
 *   0x04 TXDATA   push a word to the transmit FIFO
 *   0x08 CTRL     control (ENABLE/HOST/XCH/PHASE/POL/SSCTL, CS at 12, BL at 20)
 *   0x0C INT      interrupt control
 *   0x10 DMA      DMA control
 *   0x14 STAT     bit1 TX ready, bit3 RX ready, bit7 transfer complete
 *   0x18 PERIOD   chip-select delay
 *   0x1C FIFO     bits [7:4] RX FIFO count, bits [3:0] TX FIFO count,
 *                 write bit0 = reset FIFOs
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_SSI_FSL_CSPI_H
#define HW_SSI_FSL_CSPI_H

#include "hw/sysbus.h"
#include "hw/ssi/ssi.h"

#define TYPE_FSL_CSPI "fsl-cspi"
OBJECT_DECLARE_SIMPLE_TYPE(FslCspiState, FSL_CSPI)

#define FSL_CSPI_FIFO_LEN 8

struct FslCspiState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    SSIBus *spi;

    uint32_t ctrl;
    uint32_t intreg;
    uint32_t dmareg;
    uint32_t stat_extra;
    uint32_t period;
    uint32_t testreg;   /* TESTREG (bit14 = LBC loopback control) */

    uint32_t rx_fifo[FSL_CSPI_FIFO_LEN];
    unsigned rx_count;
    uint32_t last_tx;
    bool busy;
    uint8_t cspi_index;

    /* Transmit FIFO + timed burst (XCH-started or SMC immediate). */
    uint32_t tx_fifo[FSL_CSPI_FIFO_LEN];
    unsigned tx_count;
    bool rx_overflow;   /* STAT.RO */
    bool tc;            /* STAT.TC (W1C) */
    bool debug_enabled;
    bool rx0_enabled;
    QEMUTimer *xfer_timer;
};

#endif
