/*
 * Lattice ECP5 SPI configuration/status slave for the X32 (bring-up model).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/irq.h"
#include "migration/vmstate.h"
#include "hw/ssi/x32_fpga.h"
#include "hw/ssi/x32_dsp.h"

#define FPGA_STATUS_DONE 0x00000100u  /* ECP5 sysCONFIG LSC_READ_STATUS */

static inline bool x32_fpga_debug(void) {
    static int v = -1;
    if (v < 0) {
        v = (getenv("X32_FPGA_DEBUG") != NULL) ? 1 : 0;
    }
    return v != 0;
}

static inline bool x32_fpga_parse_dbg(void) {
    static int v = -1;
    if (v < 0) {
        v = (getenv("X32_FPGA_PARSE") != NULL) ? 1 : 0;
    }
    return v != 0;
}

static unsigned g_fpga_spi_width = 32;

void x32_fpga_set_width(unsigned bits)
{
    g_fpga_spi_width = bits;
}

/* Interpret the raw unpadded ECP5 configuration byte stream after
 * LSC_BITSTREAM_BURST (0x7A). Recognises the preamble, VERIFY_ID payload and
 * the frame count carried in LSC_PROG_INCR_RTI (0x82 0x91 <count16>). */
static void x32_fpga_bitstream_byte(X32FpgaState *s, uint8_t in)
{
    static const uint8_t preamble[5] = { 0xff, 0xff, 0xff, 0xbd, 0xb3 };
    static const uint8_t verify_id[8] = {
        0xe2, 0, 0, 0, 0x41, 0x11, 0x10, 0x43
    };

    s->bs_bytes++;
    s->bs_byte_idx++;

    if (!s->preamble_seen) {
        for (int i = 0; i < 4; i++) {
            s->bs_lane[0][i] = s->bs_lane[0][i + 1];
        }
        s->bs_lane[0][4] = in;
        if (!memcmp(s->bs_lane[0], preamble, 5)) {
            s->bs_phase = 0;
            s->preamble_seen = true;
            s->bs_seq_state = 0;
            if (x32_fpga_parse_dbg()) {
                qemu_log_mask(LOG_GUEST_ERROR,
                              "X32FPGA ECP5 preamble at byte %u (phase 0)\n",
                              s->bs_bytes - 4);
            }
        }
        return;
    }

    if (s->bs_seq_state >= 0 && s->bs_seq_state < 8) {
        if (in == verify_id[s->bs_seq_state]) {
            s->bs_seq_state++;
        } else {
            s->bs_seq_state = (in == 0xe2) ? 1 : -1;
        }
        if (s->bs_seq_state == 8) {
            s->idcode_seen = true;
            s->bs_seq_state = -1;
            if (x32_fpga_parse_dbg()) {
                qemu_log_mask(LOG_GUEST_ERROR,
                              "X32FPGA VERIFY_IDCODE 41111043 at byte %u\n",
                              s->bs_bytes);
            }
        }
        return;
    } else if (in == 0xe2 && s->bs_seq_state < 16) {
        /* Re-arm VERIFY_ID matching after RESET_CRC / dummy commands. */
        s->bs_seq_state = 1;
        return;
    }

    /* LSC_PROG_INCR_RTI (0x82) info: 0x91, then 16-bit frame count. */
    if (s->bs_seq_state == 16) {
        if (in == 0x91) {
            s->bs_seq_state = 17;
        } else {
            s->bs_seq_state = -1;
        }
        return;
    }
    if (s->bs_seq_state == 17) {
        s->bs_frames = ((uint32_t)in << 8);
        s->bs_seq_state = 18;
        return;
    }
    if (s->bs_seq_state == 18) {
        s->bs_frames |= in;
        s->bs_seq_state = -1;
        if (s->bs_frames == 7562) {
            s->configured = true;
            qemu_set_irq(s->done_irq, 1);
        }
        if (x32_fpga_parse_dbg()) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "X32FPGA PROG_INCR_RTI frames=%u bytes=%u "
                          "configured=%d\n",
                          s->bs_frames, s->bs_bytes, s->configured);
        }
        return;
    }
    if (!s->configured && in == 0x82) {
        s->bs_seq_state = 16; /* expect 0x91 next */
    }
}

/* Firmware-visible registers of the configured FPGA.  It scans 16 status
 * registers (0x000600NN via opcodes 0xC0..0xCF) and writes a routing table
 * at 0x000700NN.  Keep the last value for each so the access is observable
 * in the model (and in the X32_FPGA_PARSE trace). */
static void x32_fpga_runtime_word(X32FpgaState *s, uint32_t word)
{
    unsigned op = word >> 24;
    unsigned a = word & 0xffff;

    if (s->wr_phase == 2) {
        s->wr_phase = (word == 0x00000000u) ? 3 : 0;
        return;
    }
    if (s->wr_phase == 3) {
        s->wr_phase = 0;
        s->route_forwarded++;
        s->fpga_table[s->route_addr & 0x1ff] = word;
        if (x32_fpga_parse_dbg()) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "X32FPGA ROUTE %05x <= %08x\n", s->route_addr, word);
        }
        x32_dsp_sock_fpga_route(s->route_addr, word);
        return;
    }

    if (word == 0x00000001u) {
        s->wr_phase = 1;
        return;
    }

    if (s->wr_phase == 1) {
        s->wr_phase = 0;
        if ((word & 0xffff0000u) == 0x00070000u) {
            s->table_writes++;
            s->fpga_table[a & 0x1ff] = word;
            s->route_addr = word;
            s->wr_phase = 2;
            if (x32_fpga_parse_dbg() && s->table_writes <= 16) {
                qemu_log_mask(LOG_GUEST_ERROR,
                              "X32FPGA TABLE WRITE %04x = %08x\n", a, word);
            }
            return;
        }
    }

    if (op == 0x3c) {
        s->in_stat_read = true;
        s->stat_count = 0;
    } else if (op >= 0xc0 && op <= 0xcf) {
        s->reg_scans++;
        s->rt_resp = s->fpga_regs[op & 0xf];
        if (x32_fpga_parse_dbg()) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "X32FPGA REG SCAN op=%02x addr=%04x val=%08x\n",
                          op, s->rt_word & 0xffff, s->rt_resp);
        }
    } else if (a <= 0x000f && (word & 0x00ff0000) == 0x00060000) {
        s->fpga_regs[a] = word;
        if (x32_fpga_parse_dbg()) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "X32FPGA REG WRITE %04x = %08x\n", a, word);
        }
    } else if ((word & 0x00ff0000) == 0x00070000) {
        s->table_writes++;
        s->fpga_table[a & 0x1ff] = word;
        if (x32_fpga_parse_dbg() && s->table_writes <= 16) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "X32FPGA TABLE WRITE %04x = %08x\n", a, word);
        }
    }
}

static uint32_t x32_fpga_transfer(SSIPeripheral *dev, uint32_t value)
{
    X32FpgaState *s = X32_FPGA(dev);
    uint8_t in = value & 0xff;
    uint8_t out = 0;

    s->spi_width = g_fpga_spi_width;

    if (x32_fpga_debug()) {
        fprintf(stderr, "FPGA in %02x (w=%u)\n", in, s->spi_width);
    }

    if (s->in_stat_read) {
        /* LSC_READ_STATUS: 4 bytes after 0x3C, DONE bit reflects whether
         * the streamed configuration was recognised as a valid ECP5 image. */
        uint32_t status = s->configured ? FPGA_STATUS_DONE : 0;
        if (x32_fpga_parse_dbg() && s->stat_count == 0) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "X32FPGA LSC_READ_STATUS -> %08x (DONE=%d)\n",
                          status, s->configured);
        }
        out = (status >> (24 - 8 * s->stat_count)) & 0xff;
        if (++s->stat_count >= 4) {
            s->in_stat_read = false;
            s->rt_byte_idx = 0;
            s->rt_word = 0;
        }
        return out;
    }

    if (s->in_read_id) {
        /* READ_ID: 7 bytes after 0xE0; the last four carry the IDCODE. */
        if (s->id_count >= 3 && s->id_count < 7) {
            out = s->idcode[s->id_count - 3];
        }
        s->id_count++;
        if (s->id_count >= 7) {
            s->in_read_id = false;
            s->rt_byte_idx = 0;
            s->rt_word = 0;
        }
        return out;
    }

    if (s->in_bitstream) {
        /* Exit bitstream mode once configured and host switches back to 32-bit
         * command words (LSC_READ_STATUS / ISC_DISABLE) or sends them. */
        if (s->configured && s->spi_width >= 32 && (in == 0x3C || in == 0x26)) {
            s->in_bitstream = false;
            s->rt_word = 0;
            s->rt_byte_idx = 0;
            s->spi_byte_pos = 0;
            if (x32_fpga_parse_dbg()) {
                qemu_log_mask(LOG_GUEST_ERROR,
                              "X32FPGA config done: preamble=%d idcode=%d "
                              "frames=%u bytes=%u\n",
                              s->preamble_seen, s->idcode_seen,
                              s->bs_frames, s->bs_bytes);
            }
        } else {
            x32_fpga_bitstream_byte(s, in);
            return out;
        }
    }

    if (s->configured && !s->in_bitstream) {
        /* Configured logic: firmware speaks 32-bit words (or 1-byte padded words). */
        uint8_t byte_pos = s->spi_byte_pos;
        s->spi_byte_pos = (s->spi_byte_pos + 1) & 3;
        if (s->spi_width >= 32) {
            if (s->rt_byte_idx == 0 && byte_pos != 0) {
                return out;
            }
        }
        out = (s->rt_resp >> (24 - 8 * s->rt_byte_idx)) & 0xff;
        s->rt_word = (s->rt_word << 8) | in;
        if (++s->rt_byte_idx == 4) {
            s->rt_byte_idx = 0;
            s->rt_resp = 0;
            x32_fpga_runtime_word(s, s->rt_word);
            s->rt_word = 0;
        }
        return out;
    }

    switch (in) {
    case 0xE0: /* LSC_READ_ID */
        s->in_read_id = true;
        s->id_count = 0;
        break;
    case 0x3C: /* LSC_READ_STATUS: answer with real configuration state */
        s->in_stat_read = true;
        s->stat_count = 0;
        s->last_cmd = in;
        s->cfg_bytes = 0;
        break;
    case 0x7A: /* LSC_BITSTREAM_BURST: streamed configuration starts */
        s->in_bitstream = true;
        s->bs_phase = -1;
        s->bs_byte_idx = 0;
        memset(s->bs_lane, 0, sizeof(s->bs_lane));
        s->preamble_seen = false;
        s->idcode_seen = false;
        s->bs_seq_state = 0;
        s->bs_frames = 0;
        s->bs_bytes = 0;
        /* Once a complete valid image was recognised the part stays
         * configured; later shorter bursts must not clear DONE. */
        s->in_stat_read = false;
        s->stat_count = 0;
        s->last_cmd = in;
        s->cfg_bytes = 0;
        break;
    case 0xFF:
    case 0xC0:
    case 0xE2:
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
    X32FpgaState *s = X32_FPGA(dev);
    if (level) {
        /* CS high (deasserted for SSI_CS_LOW): reset partial SPI word framing. */
        s->spi_byte_pos = 0;
        s->in_stat_read = false;
    }
    return 1; /* active low */
}

static void x32_fpga_realize(SSIPeripheral *dev, Error **errp)
{
    X32FpgaState *s = X32_FPGA(dev);

    s->idcode[0] = 0x41;
    s->idcode[1] = 0x11;
    s->idcode[2] = 0x10;
    s->idcode[3] = 0x43; /* LFE5U-25F */
    s->in_bitstream = false;
    s->bs_phase = -1;
    s->bs_byte_idx = 0;
    memset(s->bs_lane, 0, sizeof(s->bs_lane));
    s->preamble_seen = false;
    s->idcode_seen = false;
    s->bs_seq_state = 0;
    s->bs_frames = 0;
    s->bs_bytes = 0;
    s->configured = false;
    s->in_stat_read = false;
    s->stat_count = 0;
    s->rt_word = 0;
    s->rt_byte_idx = 0;
    s->rt_resp = 0;
    s->reg_scans = 0;
    s->table_writes = 0;
    s->route_pend = false;
    s->route_skip = 0;
    s->route_addr = 0;
    s->route_forwarded = 0;
    s->spi_byte_pos = 0;
    s->wr_phase = 0;
    qdev_init_gpio_out_named(DEVICE(dev), &s->done_irq, "done", 1);
}

static const VMStateDescription vmstate_x32_fpga = {
    .name = TYPE_X32_FPGA,
    .version_id = 2,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8_ARRAY(idcode, X32FpgaState, 4),
        VMSTATE_INT32(id_count, X32FpgaState),
        VMSTATE_BOOL(in_read_id, X32FpgaState),
        VMSTATE_UINT8(last_cmd, X32FpgaState),
        VMSTATE_UINT32(cfg_bytes, X32FpgaState),
        VMSTATE_UINT8_2DARRAY(bs_lane, X32FpgaState, 4, 5),
        VMSTATE_INT32(bs_phase, X32FpgaState),
        VMSTATE_UINT32(bs_byte_idx, X32FpgaState),
        VMSTATE_BOOL(in_bitstream, X32FpgaState),
        VMSTATE_BOOL(preamble_seen, X32FpgaState),
        VMSTATE_BOOL(idcode_seen, X32FpgaState),
        VMSTATE_INT32(bs_seq_state, X32FpgaState),
        VMSTATE_UINT32(bs_frames, X32FpgaState),
        VMSTATE_UINT32(bs_bytes, X32FpgaState),
        VMSTATE_BOOL(configured, X32FpgaState),
        VMSTATE_BOOL(in_stat_read, X32FpgaState),
        VMSTATE_INT32(stat_count, X32FpgaState),
        VMSTATE_UINT32(rt_word, X32FpgaState),
        VMSTATE_INT32(rt_byte_idx, X32FpgaState),
        VMSTATE_UINT32_V(rt_resp, X32FpgaState, 2),
        VMSTATE_UINT32_ARRAY(fpga_regs, X32FpgaState, 16),
        VMSTATE_UINT32_ARRAY(fpga_table, X32FpgaState, 512),
        VMSTATE_UINT32(reg_scans, X32FpgaState),
        VMSTATE_UINT32(table_writes, X32FpgaState),
        VMSTATE_BOOL_V(route_pend, X32FpgaState, 2),
        VMSTATE_INT32_V(route_skip, X32FpgaState, 2),
        VMSTATE_UINT32_V(route_addr, X32FpgaState, 2),
        VMSTATE_UINT32_V(route_forwarded, X32FpgaState, 2),
        VMSTATE_UINT8_V(spi_byte_pos, X32FpgaState, 2),
        VMSTATE_UINT8_V(wr_phase, X32FpgaState, 2),
        VMSTATE_END_OF_LIST()
    }
};

static void x32_fpga_reset(DeviceState *dev)
{
    X32FpgaState *s = X32_FPGA(dev);
    memset(s->bs_lane, 0, sizeof(s->bs_lane));
    s->bs_phase = -1;
    s->bs_byte_idx = 0;
    s->in_bitstream = false;
    s->preamble_seen = false;
    s->idcode_seen = false;
    s->bs_seq_state = -1;
    s->bs_frames = 0;
    s->bs_bytes = 0;
    s->configured = false;
    qemu_set_irq(s->done_irq, 0);
    s->in_stat_read = false;
    s->stat_count = 0;
    s->rt_word = 0;
    s->rt_byte_idx = 0;
    s->rt_resp = 0;
    s->route_pend = false;
    s->route_skip = 0;
    s->route_addr = 0;
    s->route_forwarded = 0;
    s->spi_byte_pos = 0;
    s->wr_phase = 0;
    memset(s->fpga_regs, 0, sizeof(s->fpga_regs));
    memset(s->fpga_table, 0, sizeof(s->fpga_table));
    s->reg_scans = 0;
    s->table_writes = 0;
}

static void x32_fpga_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    SSIPeripheralClass *k = SSI_PERIPHERAL_CLASS(klass);

    k->realize = x32_fpga_realize;
    k->transfer = x32_fpga_transfer;
    k->set_cs = x32_fpga_cs_polarity;
    k->cs_polarity = SSI_CS_LOW;
    device_class_set_legacy_reset(dc, x32_fpga_reset);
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
