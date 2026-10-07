/*
 * Lattice ECP5 SPI configuration/status slave for the X32 (bring-up model).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "migration/vmstate.h"
#include "hw/ssi/x32_fpga.h"

static uint32_t x32_fpga_transfer(SSIPeripheral *dev, uint32_t value)
{
    X32FpgaState *s = X32_FPGA(dev);
    uint8_t in = value & 0xff;
    uint8_t out = 0;

    if (getenv("X32_FPGA_DEBUG")) {
        fprintf(stderr, "FPGA in %02x\n", in);
    }

    if (s->in_read_id) {
        /* READ_ID: 7 bytes after 0xE0; the last four carry the IDCODE. */
        if (s->id_count >= 3 && s->id_count < 7) {
            out = s->idcode[s->id_count - 3];
        }
        s->id_count++;
        if (s->id_count >= 7) {
            s->in_read_id = false;
        }
        return out;
    }

    switch (in) {
    case 0xE0: /* LSC_READ_ID */
        s->in_read_id = true;
        s->id_count = 0;
        break;
    case 0xFF:
    case 0xC0:
    case 0xE2:
    case 0x3C:
    case 0x7A: /* bitmap / program commands: accepted */
        s->last_cmd = in;
        s->cfg_bytes = 0;
        break;
    default:
        s->cfg_bytes++;
        break;
    }
    return out;
}

static int x32_fpga_cs_polarity(SSIPeripheral *dev, bool level)
{
    return 1; /* active low */
}

static void x32_fpga_realize(SSIPeripheral *dev, Error **errp)
{
    X32FpgaState *s = X32_FPGA(dev);

    s->idcode[0] = 0x41;
    s->idcode[1] = 0x11;
    s->idcode[2] = 0x10;
    s->idcode[3] = 0x43; /* LFE5U-25F */
}

static const VMStateDescription vmstate_x32_fpga = {
    .name = TYPE_X32_FPGA,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8_ARRAY(idcode, X32FpgaState, 4),
        VMSTATE_INT32(id_count, X32FpgaState),
        VMSTATE_BOOL(in_read_id, X32FpgaState),
        VMSTATE_UINT8(last_cmd, X32FpgaState),
        VMSTATE_UINT32(cfg_bytes, X32FpgaState),
        VMSTATE_END_OF_LIST()
    }
};

static void x32_fpga_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    SSIPeripheralClass *k = SSI_PERIPHERAL_CLASS(klass);

    k->realize = x32_fpga_realize;
    k->transfer = x32_fpga_transfer;
    k->set_cs = x32_fpga_cs_polarity;
    k->cs_polarity = SSI_CS_LOW;
    dc->vmsd = &vmstate_x32_fpga;
}

static const TypeInfo x32_fpga_types[] = {
    {
        .name          = TYPE_X32_FPGA,
        .parent        = TYPE_SSI_PERIPHERAL,
        .instance_size = sizeof(X32FpgaState),
        .class_init    = x32_fpga_class_init,
    },
};

DEFINE_TYPES(x32_fpga_types)
