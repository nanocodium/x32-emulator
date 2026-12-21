/*
 * Lattice ECP5 SPI configuration/status slave for the X32 (bring-up model).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "migration/vmstate.h"
#include "hw/ssi/x32_fpga.h"
#include "hw/ssi/x32_dsp.h"

#define FPGA_STATUS_DONE 0x00000100u  /* ECP5 sysCONFIG LSC_READ_STATUS */

/* Interpret the ECP5 configuration bytes streamed after LSC_BITSTREAM_BURST.
 * Recognises the preamble, VERIFY_ID payload and the frame count carried in
 * the LSC_PROG_INCR_RTI info bytes (Trellis bitstream format). */
static void x32_fpga_bitstream_byte(X32FpgaState *s, uint8_t in)
{
    static const uint8_t preamble[5] = { 0xff, 0xff, 0xff, 0xbd, 0xb3 };
    static const uint8_t verify_id[8] = {
        0xe2, 0, 0, 0, 0x41, 0x11, 0x10, 0x43
    };
    int lane;

    s->bs_bytes++;

    /* Recover the byte phase by looking for the ECP5 preamble in any of the
     * four byte lanes of the 32-bit SPI words. */
    if (s->bs_phase < 0) {
        for (lane = 0; lane < 4; lane++) {
            if (lane != (int)(s->bs_byte_idx % 4)) {
                continue; /* this byte belongs to a different lane */
            }
            int i;
            for (i = 0; i < 4; i++) {
                s->bs_lane[lane][i] = s->bs_lane[lane][i + 1];
            }
            s->bs_lane[lane][4] = in;
            if (!memcmp(s->bs_lane[lane], preamble, 5)) {
                s->bs_phase = (s->bs_byte_idx % 4);
                if (s->bs_phase != lane) {
                    s->bs_phase = lane; /* lane seen now = current phase */
                }
                s->preamble_seen = true;
                s->bs_seq_state = 0;
                if (getenv("X32_FPGA_PARSE")) {
                    qemu_log_mask(LOG_GUEST_ERROR,
                                  "X32FPGA ECP5 preamble at byte %u "
                                  "(phase %d)\n", s->bs_bytes - 4,
                                  s->bs_phase);
                }
                return;
            }
        }
        s->bs_byte_idx++;
        return;
    }
    s->bs_byte_idx++;
    if ((s->bs_byte_idx % 4) != s->bs_phase) {
        return; /* padding byte of the 32-bit SPI word */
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
            if (getenv("X32_FPGA_PARSE")) {
                qemu_log_mask(LOG_GUEST_ERROR,
                              "X32FPGA VERIFY_IDCODE 41111043 at byte %u\n",
                              s->bs_bytes);
            }
        }
        return;
    } else if (in == 0xe2) {
        /* Re-arm VERIFY_ID matching after RESET_CRC / dummy commands. */
        s->bs_seq_state = 1;
        return;
    }

    /* LSC_PROG_INCR_RTI (0x82) info: 0x91, then 16-bit frame count. */
    if (in == 0x82) {
        s->bs_seq_state = 16; /* expect 0x91 next */
        return;
    }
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
        }
        if (getenv("X32_FPGA_PARSE")) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "X32FPGA PROG_INCR_RTI frames=%u bytes=%u "
                          "configured=%d\n",
                          s->bs_frames, s->bs_bytes, s->configured);
        }
    }
}

/*
 * Messages on the AES50 connection, little endian:
 *   u32 magic, u16 kind, u16 words, then the words.
 * Kind 2 has one word, the down bits as in register 0xF.  Kinds 0 and 1 are a
 * control packet received on port A or B, as it goes into a receive slot.
 */
#define AES50_MSG_MAGIC 0x58303541u /* "A50X" */
#define AES50_MSG_STATE 2

static void x32_fpga_aes50_message(X32FpgaState *s, unsigned kind,
                                   const uint8_t *data, unsigned words)
{
    unsigned slot, i;

    if (kind == AES50_MSG_STATE) {
        s->aes50_down = ldl_le_p(data) & 0xcu;
        for (i = 0; i < 2; i++) {
            if (s->aes50_down & (4u << i)) {
                s->aes50_full[i] = 0;
            }
        }
        return;
    }
    if (kind > 1) {
        return;
    }
    if (!(s->aes50_full[kind] & 1)) {
        slot = 0;
    } else if (!(s->aes50_full[kind] & 2)) {
        slot = 1;
    } else {
        return; /* lost, as on the wire: stage boxes repeat their packets */
    }
    memset(s->aes50_rx[kind][slot], 0, sizeof(s->aes50_rx[kind][slot]));
    for (i = 0; i < words; i++) {
        s->aes50_rx[kind][slot][i] = ldl_le_p(data + 4 * i);
    }
    s->aes50_full[kind] |= 1u << slot;
}

static void x32_fpga_aes50_poll(X32FpgaState *s)
{
    for (;;) {
        size_t want = 8;

        if (s->aes50_in_len >= 8) {
            unsigned words = lduw_le_p(s->aes50_in + 6);

            if (ldl_le_p(s->aes50_in) != AES50_MSG_MAGIC || words == 0 ||
                words > X32_FPGA_AES50_SLOT_WORDS) {
                /* Not a message: look for the next one byte by byte. */
                memmove(s->aes50_in, s->aes50_in + 1, --s->aes50_in_len);
                continue;
            }
            want = 8 + 4 * words;
            if (s->aes50_in_len == want) {
                x32_fpga_aes50_message(s, lduw_le_p(s->aes50_in + 4),
                                       s->aes50_in + 8, words);
                s->aes50_in_len = 0;
                continue;
            }
        }
        size_t n = x32_dsp_sock_aes50_recv(s->aes50_in + s->aes50_in_len,
                                           want - s->aes50_in_len);
        if (n == 0) {
            return;
        }
        s->aes50_in_len += n;
    }
}

static bool x32_fpga_is_aes50_access(uint32_t word)
{
    uint32_t bank = word & 0x7fff0000u;

    return bank == 0x00040000u || bank == 0x00050000u || word == 0x8000000fu;
}

static uint32_t x32_fpga_aes50_read(X32FpgaState *s, uint32_t addr)
{
    unsigned port = (addr >> 16) & 1;
    unsigned off = addr & 0xffff;

    if (addr == 0xf) {
        x32_fpga_aes50_poll(s);
        return s->aes50_down;
    }
    if (off == 0x3002) {
        x32_fpga_aes50_poll(s);
        return s->aes50_full[port];
    }
    if (off >= 0x2000 && off < 0x2000 + 2 * X32_FPGA_AES50_SLOT_WORDS) {
        return s->aes50_rx[port][(off >> 8) & 1][off & 0xff];
    }
    return 0;
}

static void x32_fpga_aes50_write(X32FpgaState *s, uint32_t addr, uint32_t val)
{
    if ((addr & 0xffff) == 0x3002) {
        s->aes50_full[(addr >> 16) & 1] &= ~val;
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
        if (getenv("X32_FPGA_PARSE")) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "X32FPGA ROUTE %05x <= %08x\n", s->route_addr, word);
        }
        x32_dsp_sock_fpga_route(s->route_addr, word);
        return;
    }

    if (s->wr_phase == 4) {
        if (word != 0x00000000u) {
            s->wr_phase = 0;
            return;
        }
        s->wr_phase = 5;
        if (s->aes50_addr & 0x80000000u) {
            s->rd_value = x32_fpga_aes50_read(s, s->aes50_addr & 0x7fffffffu);
        }
        return;
    }
    if (s->wr_phase == 5) {
        s->wr_phase = 0;
        s->rd_value = 0;
        if (!(s->aes50_addr & 0x80000000u)) {
            x32_fpga_aes50_write(s, s->aes50_addr, word);
        }
        return;
    }

    if (word == 0x00000001u) {
        s->wr_phase = 1;
        return;
    }

    if (s->wr_phase == 1) {
        s->wr_phase = 0;
        if (x32_fpga_is_aes50_access(word)) {
            s->aes50_addr = word;
            s->wr_phase = 4;
            return;
        }
        if ((word & 0xffff0000u) == 0x00070000u) {
            s->table_writes++;
            s->fpga_table[a & 0x1ff] = word;
            s->route_addr = word;
            s->wr_phase = 2;
            if (getenv("X32_FPGA_PARSE") && s->table_writes <= 16) {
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
        if (getenv("X32_FPGA_PARSE")) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "X32FPGA REG SCAN op=%02x addr=%04x val=%08x\n",
                          op, s->rt_word & 0xffff, s->fpga_regs[op & 0xf]);
        }
    } else if (a <= 0x000f && (word & 0x00ff0000) == 0x00060000) {
        s->fpga_regs[a] = word;
        if (getenv("X32_FPGA_PARSE")) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "X32FPGA REG WRITE %04x = %08x\n", a, word);
        }
    } else if ((word & 0x00ff0000) == 0x00070000) {
        s->table_writes++;
        s->fpga_table[a & 0x1ff] = word;
        if (getenv("X32_FPGA_PARSE") && s->table_writes <= 16) {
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
    uint8_t byte_pos = s->spi_byte_pos;
    s->spi_byte_pos = (s->spi_byte_pos + 1) & 3;

    if (getenv("X32_FPGA_DEBUG")) {
        fprintf(stderr, "FPGA in %02x\n", in);
    }

    if (s->in_stat_read) {
        /* LSC_READ_STATUS: 4 bytes after 0x3C, DONE bit reflects whether
         * the streamed configuration was recognised as a valid ECP5 image. */
        uint32_t status = s->configured ? FPGA_STATUS_DONE : 0;
        if (getenv("X32_FPGA_PARSE") && s->stat_count == 0) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "X32FPGA LSC_READ_STATUS -> %08x (DONE=%d)\n",
                          status, s->configured);
        }
        out = (status >> (24 - 8 * s->stat_count)) & 0xff;
        if (++s->stat_count >= 4) {
            s->in_stat_read = false;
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
        }
        return out;
    }

    if (s->in_bitstream) {
        if (s->configured && byte_pos == 0 && (in == 0x3C || in == 0x26)) {
            /* STATUS read / ISC_DISABLE end the configuration burst on word boundary. */
            s->in_bitstream = false;
            s->rt_word = 0;
            s->rt_byte_idx = 0;
            if (getenv("X32_FPGA_PARSE")) {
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
        /* Configured logic: firmware speaks 32-bit words aligned to byte_pos 0..3. */
        if (s->rt_byte_idx == 0 && byte_pos != 0) {
            return out;
        }
        if (s->wr_phase == 5) {
            out = s->rd_value >> (24 - 8 * s->rt_byte_idx);
        }
        s->rt_word = (s->rt_word << 8) | in;
        if (++s->rt_byte_idx == 4) {
            s->rt_byte_idx = 0;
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
    s->reg_scans = 0;
    s->table_writes = 0;
    s->route_pend = false;
    s->route_skip = 0;
    s->route_addr = 0;
    s->route_forwarded = 0;
    s->spi_byte_pos = 0;
    s->wr_phase = 0;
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
        VMSTATE_UINT32_ARRAY(fpga_regs, X32FpgaState, 16),
        VMSTATE_UINT32_ARRAY(fpga_table, X32FpgaState, 512),
        VMSTATE_UINT32(reg_scans, X32FpgaState),
        VMSTATE_UINT32(table_writes, X32FpgaState),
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
