/*
 * Freescale i.MX25 CSPI controller (used by the Behringer X32 firmware).
 *
 * Register model (i.MX25/i.MX35 CSPI):
 *   CONREG  bit0 EN, bit1 MODE (master), bit2 XCH (start burst, self-clears),
 *           bit3 SMC (start immediately on TXDATA write), 16-18 DATARATE
 *           (ipg_clk / 2^(n+2)), 20-31 BURST_LENGTH-1 (bits per word).
 *   INTREG  bit0 TEEN, 1 THEN, 2 TFEN, 3 RREN, 4 RHEN, 5 RFEN, 6 ROEN,
 *           7 TCEN.
 *   STATREG bit0 TE, 1 TH, 2 TF, 3 RR, 4 RH, 5 RF, 6 RO (W1C),
 *           7 TC (W1C).
 *   TESTREG bits[3:0] TXCNT, bits[7:4] RXCNT.
 *
 * Transfers take real (virtual) time: each word costs
 * (BURST_LENGTH bits) / (ipg_clk / 2^(DATARATE+2)). The X32 firmware's
 * FIQ-driven CSPI1 streaming engine depends on the TC interrupt arriving
 * after the burst, not instantaneously.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "migration/vmstate.h"
#include "hw/ssi/fsl_cspi.h"
#include "hw/ssi/x32_dsp.h"
#include "hw/ssi/x32_fpga.h"

#define CSPI_RXDATA   0x00
#define CSPI_TXDATA   0x04
#define CSPI_CTRL     0x08
#define CSPI_INT      0x0C
#define CSPI_DMA      0x10
#define CSPI_STAT     0x14
#define CSPI_PERIOD   0x18
#define CSPI_FIFO     0x1C

#define CON_EN        (1u << 0)
#define CON_XCH       (1u << 2)
#define CON_SMC       (1u << 3)

#define ST_TE  (1u << 0)
#define ST_TH  (1u << 1)
#define ST_TF  (1u << 2)
#define ST_RR  (1u << 3)
#define ST_RH  (1u << 4)
#define ST_RF  (1u << 5)
#define ST_RO  (1u << 6)
#define ST_TC  (1u << 7)

#define CSPI_IPG_CLK_HZ 66500000ull

static uint32_t cspi_stat(FslCspiState *s)
{
    uint32_t v = 0;

    if (s->tx_count == 0) {
        v |= ST_TE;
    }
    if (s->tx_count <= FSL_CSPI_FIFO_LEN / 2) {
        v |= ST_TH;
    }
    if (s->tx_count >= FSL_CSPI_FIFO_LEN) {
        v |= ST_TF;
    }
    if (s->rx_count > 0) {
        v |= ST_RR;
    }
    if (s->rx_count >= FSL_CSPI_FIFO_LEN / 2) {
        v |= ST_RH;
    }
    if (s->rx_count >= FSL_CSPI_FIFO_LEN) {
        v |= ST_RF;
    }
    if (s->rx_overflow) {
        v |= ST_RO;
    }
    if (s->tc) {
        v |= ST_TC;
    }
    return v;
}

static void cspi_update_irq(FslCspiState *s)
{
    qemu_set_irq(s->irq, (cspi_stat(s) & s->intreg & 0xff) != 0);
}

static void cspi_reset_fifos(FslCspiState *s)
{
    s->rx_count = 0;
    s->tx_count = 0;
    s->busy = false;
    if (s->xfer_timer) {
        timer_del(s->xfer_timer);
    }
}

static void cspi_push_rx(FslCspiState *s, uint32_t rx)
{
    if (s->rx_count < FSL_CSPI_FIFO_LEN) {
        s->rx_fifo[s->rx_count++] = rx;
    } else {
        s->rx_overflow = true;
    }
}

/* Shift one 32-bit word MSB-first over the SSI bus. */
static FILE *cspi_rec_file(void)
{
    /* X32_CSPI_REC=path: record CSPI1 words as "t_ns cs word reply". */
    static FILE *f;
    static bool tried;
    if (!tried) {
        const char *p = getenv("X32_CSPI_REC");
        tried = true;
        if (p) {
            f = fopen(p, "w");
        }
    }
    return f;
}

static FILE *cspi2_rec_file(void)
{
    /* X32_CSPI2_REC=path: record FPGA-bus (CSPI2) words for RE of the
     * configured FPGA protocol.  Same "t_ns cs word reply" format. */
    static FILE *f;
    static bool tried;
    if (!tried) {
        const char *p = getenv("X32_CSPI2_REC");
        tried = true;
        if (p) {
            f = fopen(p, "w");
        }
    }
    return f;
}

static void cspi_shift_word(FslCspiState *s, uint32_t val)
{
    uint8_t cs = (s->ctrl >> 12) & 3;
    unsigned bits = ((s->ctrl >> 20) & 0xfff) + 1;

    s->last_tx = val;
    if (s->debug_enabled) {
        fprintf(stderr, "CSPI%u@%08x tx (ctrl=%08x cs=%u bits=%u) %08x\n",
                s->cspi_index, (unsigned)s->iomem.addr, s->ctrl, cs, bits, val);
    }
    /* i.MX25 TESTREG.LBC (bit 14): internal loopback connects TX to RX. */
    if (s->testreg & (1u << 14)) {
        uint32_t mask = (bits >= 32) ? 0xffffffffu : ((1u << bits) - 1u);
        cspi_push_rx(s, val & mask);
        return;
    }
    if (s->cspi_index == 0 && x32_dsp_sock_enabled()) {
        int64_t t_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        uint32_t rx = x32_dsp_sock_exchange(cs, val, t_ns);
        cspi_push_rx(s, rx);
        if (cspi_rec_file()) {
            fprintf(cspi_rec_file(), "%" PRId64 " %u %08x %08x\n",
                    t_ns, cs, val, rx);
        }
        return;
    }
    if (!QTAILQ_EMPTY(&BUS(s->spi)->children)) {
        uint32_t rx = 0;
        /* Respect BURST_LENGTH for 1..32-bit bursts; keep 4-byte MSB-first
         * framing for 33-bit+ words used by X32 CSPI1/CSPI2 controllers. */
        int nbytes = (bits <= 32) ? (int)((bits + 7) / 8) : 4;
        uint32_t tx = (bits < 32) ? (val & ((1u << bits) - 1u)) : val;
        if (s->cspi_index == 0) {
            x32_dsp_select_cs(cs);
        } else if (s->cspi_index == 1) {
            /* Only CS0 is wired to the ECP5 FPGA on 0x50004000; CS1 drives a
             * separate peripheral and must never shift into the FPGA register. */
            if (cs != 0) {
                cspi_push_rx(s, 0);
                return;
            }
            x32_fpga_set_width(bits);
        }
        for (int i = nbytes - 1; i >= 0; i--) {
            rx = (rx << 8) |
                 (ssi_transfer(s->spi, (tx >> (i * 8)) & 0xff) & 0xff);
        }
        cspi_push_rx(s, rx);
        if (s->cspi_index == 0 && cspi_rec_file()) {
            fprintf(cspi_rec_file(), "%" PRId64 " %u %08x %08x\n",
                    qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), cs, val, rx);
        } else if (s->cspi_index == 1 && cspi2_rec_file()) {
            fprintf(cspi2_rec_file(), "%" PRId64 " %u %08x %08x\n",
                    qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), cs, val, rx);
        }
    } else if (s->rx0_enabled) {
        /* bring-up probe aid only: zero responses on a childless bus */
        cspi_push_rx(s, 0);
    }
}

static uint64_t cspi_word_ns(FslCspiState *s)
{
    unsigned rate = (s->ctrl >> 16) & 7;
    unsigned bits = ((s->ctrl >> 20) & 0xfff) + 1;
    uint64_t hz = CSPI_IPG_CLK_HZ >> (rate + 2);

    if (!hz) {
        hz = 1;
    }
    return (uint64_t)bits * 1000000000ull / hz;
}

/*
 * One word has finished shifting: move it over the bus, then continue with
 * the next queued word or complete the burst (XCH clears, TC sets).
 * Words leave the TX FIFO at the wire rate, which paces the firmware (its
 * boot sender only waits for "TX FIFO half empty").
 */
static void cspi_xfer_done(void *opaque)
{
    FslCspiState *s = opaque;

    if (s->tx_count) {
        cspi_shift_word(s, s->tx_fifo[0]);
        memmove(s->tx_fifo, s->tx_fifo + 1,
                (s->tx_count - 1) * sizeof(uint32_t));
        s->tx_count--;
    }
    if (s->tx_count && (s->ctrl & CON_EN)) {
        timer_mod(s->xfer_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  cspi_word_ns(s));
    } else {
        s->busy = false;
        s->ctrl &= ~CON_XCH;
        s->tc = true;
    }
    cspi_update_irq(s);
}

static void cspi_start_burst(FslCspiState *s)
{
    if (s->busy || s->tx_count == 0 || !(s->ctrl & CON_EN)) {
        if (!s->tx_count) {
            s->ctrl &= ~CON_XCH;
        }
        return;
    }
    s->busy = true;
    s->tc = false;
    timer_mod(s->xfer_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
              cspi_word_ns(s));
}

static uint64_t fsl_cspi_read(void *opaque, hwaddr offset, unsigned size)
{
    FslCspiState *s = FSL_CSPI(opaque);
    uint32_t v = 0;

    switch (offset) {
    case CSPI_RXDATA:
        if (s->rx_count > 0) {
            v = s->rx_fifo[0];
            memmove(s->rx_fifo, s->rx_fifo + 1,
                    (s->rx_count - 1) * sizeof(uint32_t));
            s->rx_count--;
            cspi_update_irq(s);
        }
        break;
    case CSPI_CTRL:
        v = s->ctrl;
        break;
    case CSPI_INT:
        v = s->intreg;
        break;
    case CSPI_DMA:
        v = s->dmareg;
        break;
    case CSPI_STAT:
        v = cspi_stat(s);
        break;
    case CSPI_PERIOD:
        v = s->period;
        break;
    case CSPI_FIFO:
        v = (s->testreg & (1u << 14)) |
            (((uint32_t)s->rx_count & 0xf) << 4) |
            (s->tx_count & 0xf);
        break;
    case CSPI_TXDATA:
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented read @ 0x%" HWADDR_PRIx
                      "\n", __func__, offset);
        break;
    }
    return v;
}

static void fsl_cspi_write(void *opaque, hwaddr offset, uint64_t value,
                           unsigned size)
{
    FslCspiState *s = FSL_CSPI(opaque);
    uint32_t val = value;

    switch (offset) {
    case CSPI_TXDATA:
        /* Queue; SMC starts shifting as soon as data is in the FIFO. */
        if (s->tx_count < FSL_CSPI_FIFO_LEN) {
            s->tx_fifo[s->tx_count++] = val;
        }
        if (s->ctrl & CON_SMC) {
            cspi_start_burst(s);
        }
        cspi_update_irq(s);
        break;
    case CSPI_CTRL:
        s->ctrl = val;
        if ((val & CON_XCH) || ((val & CON_SMC) && s->tx_count)) {
            cspi_start_burst(s);
        }
        if (!(val & CON_EN)) {
            cspi_reset_fifos(s);
        }
        cspi_update_irq(s);
        break;
    case CSPI_INT:
        s->intreg = val;
        cspi_update_irq(s);
        break;
    case CSPI_DMA:
        s->dmareg = val;
        break;
    case CSPI_STAT:
        if (val & ST_TC) {
            s->tc = false;
        }
        if (val & ST_RO) {
            s->rx_overflow = false;
        }
        cspi_update_irq(s);
        break;
    case CSPI_PERIOD:
        s->period = val;
        break;
    case CSPI_FIFO:
        /* i.MX25 TESTREG: bit 14 = LBC (internal loopback control). */
        s->testreg = val & (1u << 14);
        break;
    case CSPI_RXDATA:
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented write @ 0x%" HWADDR_PRIx
                      " value 0x%x\n", __func__, offset, val);
        break;
    }
}

static const MemoryRegionOps fsl_cspi_ops = {
    .read = fsl_cspi_read,
    .write = fsl_cspi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static void fsl_cspi_reset(DeviceState *dev)
{
    FslCspiState *s = FSL_CSPI(dev);

    cspi_reset_fifos(s);
    s->ctrl = 0;
    s->intreg = 0;
    s->dmareg = 0;
    s->stat_extra = 0;
    s->period = 0;
    s->testreg = 0;
    s->last_tx = 0;
    s->rx_overflow = false;
    s->tc = false;
    qemu_set_irq(s->irq, 0);
}

static void fsl_cspi_init(Object *obj)
{
    FslCspiState *s = FSL_CSPI(obj);

    s->debug_enabled = getenv("X32_CSPI_DEBUG") != NULL;
    s->rx0_enabled = getenv("X32_CSPI_RX0") != NULL;
    s->spi = ssi_create_bus(DEVICE(obj), "spi");
    memory_region_init_io(&s->iomem, obj, &fsl_cspi_ops, s, TYPE_FSL_CSPI,
                          0x40);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
    s->xfer_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, cspi_xfer_done, s);
}

static const VMStateDescription vmstate_fsl_cspi = {
    .name = TYPE_FSL_CSPI,
    .version_id = 3,
    .minimum_version_id = 2,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ctrl, FslCspiState),
        VMSTATE_UINT32(intreg, FslCspiState),
        VMSTATE_UINT32(dmareg, FslCspiState),
        VMSTATE_UINT32(stat_extra, FslCspiState),
        VMSTATE_UINT32(period, FslCspiState),
        VMSTATE_UINT32_V(testreg, FslCspiState, 3),
        VMSTATE_UINT32(last_tx, FslCspiState),
        VMSTATE_UINT32_ARRAY(rx_fifo, FslCspiState, FSL_CSPI_FIFO_LEN),
        VMSTATE_UINT32(rx_count, FslCspiState),
        VMSTATE_UINT32_ARRAY(tx_fifo, FslCspiState, FSL_CSPI_FIFO_LEN),
        VMSTATE_UINT32(tx_count, FslCspiState),
        VMSTATE_BOOL(rx_overflow, FslCspiState),
        VMSTATE_BOOL(tc, FslCspiState),
        VMSTATE_BOOL(busy, FslCspiState),
        VMSTATE_TIMER_PTR(xfer_timer, FslCspiState),
        VMSTATE_END_OF_LIST()
    }
};

static const Property fsl_cspi_properties[] = {
    DEFINE_PROP_UINT8("cspi-index", FslCspiState, cspi_index, 0),
};

static void fsl_cspi_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_props(dc, fsl_cspi_properties);
    device_class_set_legacy_reset(dc, fsl_cspi_reset);
    dc->vmsd = &vmstate_fsl_cspi;
}

static const TypeInfo fsl_cspi_types[] = {
    {
        .name           = TYPE_FSL_CSPI,
        .parent         = TYPE_SYS_BUS_DEVICE,
        .instance_size  = sizeof(FslCspiState),
        .instance_init  = fsl_cspi_init,
        .class_init     = fsl_cspi_class_init,
    },
};

DEFINE_TYPES(fsl_cspi_types)
