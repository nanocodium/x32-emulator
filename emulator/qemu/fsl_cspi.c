/*
 * Freescale i.MX25 CSPI controller (used by the Behringer X32 firmware).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "migration/vmstate.h"
#include "hw/qdev-properties.h"
#include "hw/ssi/fsl_cspi.h"

#define CSPI_RXDATA   0x00
#define CSPI_TXDATA   0x04
#define CSPI_CTRL     0x08
#define CSPI_INT      0x0C
#define CSPI_DMA      0x10
#define CSPI_STAT     0x14
#define CSPI_PERIOD   0x18
#define CSPI_FIFO     0x1C

#define STAT_TX_READY (1u << 1)
#define STAT_RX_READY (1u << 3)
#define STAT_TC       (1u << 7)

static void cspi_reset_fifos(FslCspiState *s)
{
    s->rx_count = 0;
    s->busy = false;
}

static void cspi_update_irq(FslCspiState *s)
{
    /* RX-ready / TX-empty interrupt wiring is not needed for bring-up. */
    qemu_set_irq(s->irq, false);
}

static uint64_t fsl_cspi_read(void *opaque, hwaddr offset, unsigned size)
{
    FslCspiState *s = FSL_CSPI(opaque);
    uint32_t v = 0;

    switch (offset) {
    case CSPI_RXDATA:
        if (s->rx_count > 0) {
            v = s->rx_fifo[0];
            memmove(s->rx_fifo, s->rx_fifo + 1, (s->rx_count - 1) * sizeof(uint32_t));
            s->rx_count--;
        } else {
            v = 0;
        }
        break;
    case CSPI_TXDATA:
        v = 0;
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
        v = STAT_TX_READY | STAT_TC;
        if (s->rx_count > 0) {
            v |= STAT_RX_READY;
        }
        v |= s->stat_extra;
        break;
    case CSPI_PERIOD:
        v = s->period;
        break;
    case CSPI_FIFO:
        v = ((uint32_t)s->rx_count << 4);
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
        s->last_tx = val;
        if (getenv("X32_CSPI_DEBUG")) {
            fprintf(stderr, "CSPI@%08x tx (ctrl=%08x) %08x\n",
                    (unsigned)s->iomem.addr, s->ctrl, val);
        }
        /*
         * Transfer one word. With no slave attached the bus yields nothing;
         * X32_CSPI_RX0=1 is an explicit bring-up aid that supplies zero
         * responses so the firmware's next dependency can be observed.
         */
        if (!QTAILQ_EMPTY(&BUS(s->spi)->children)) {
            uint32_t rx = 0;
            int i;
            for (i = 3; i >= 0; i--) {
                rx = (rx << 8) |
                     (ssi_transfer(s->spi, (val >> (i * 8)) & 0xff) & 0xff);
            }
            if (s->rx_count < FSL_CSPI_FIFO_LEN) {
                s->rx_fifo[s->rx_count++] = rx;
            }
        } else if (getenv("X32_CSPI_RX0")) {
            if (s->rx_count < FSL_CSPI_FIFO_LEN) {
                s->rx_fifo[s->rx_count++] = 0;
            }
        }
        cspi_update_irq(s);
        break;
    case CSPI_RXDATA:
        break;
    case CSPI_CTRL:
        s->ctrl = val;
        break;
    case CSPI_INT:
        s->intreg = val;
        break;
    case CSPI_DMA:
        s->dmareg = val;
        break;
    case CSPI_STAT:
        s->stat_extra &= ~val; /* W1C for status flags */
        break;
    case CSPI_PERIOD:
        s->period = val;
        break;
    case CSPI_FIFO:
        if (val & 1) {
            cspi_reset_fifos(s);
        }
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
    s->last_tx = 0;
}

static void fsl_cspi_init(Object *obj)
{
    FslCspiState *s = FSL_CSPI(obj);

    s->spi = ssi_create_bus(DEVICE(obj), "spi");
    memory_region_init_io(&s->iomem, obj, &fsl_cspi_ops, s, TYPE_FSL_CSPI, 0x40);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static const VMStateDescription vmstate_fsl_cspi = {
    .name = TYPE_FSL_CSPI,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ctrl, FslCspiState),
        VMSTATE_UINT32(intreg, FslCspiState),
        VMSTATE_UINT32(dmareg, FslCspiState),
        VMSTATE_UINT32(stat_extra, FslCspiState),
        VMSTATE_UINT32(period, FslCspiState),
        VMSTATE_UINT32(last_tx, FslCspiState),
        VMSTATE_UINT32_ARRAY(rx_fifo, FslCspiState, FSL_CSPI_FIFO_LEN),
        VMSTATE_UINT32(rx_count, FslCspiState),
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
