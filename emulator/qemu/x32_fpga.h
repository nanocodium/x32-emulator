/*
 * Lattice ECP5 SPI configuration/status slave for the X32 FPGA bus.
 *
 * At boot the stock firmware resets the FPGA (GPIO) and issues LSC_READ_ID
 * (0xE0 + 7 dummy bytes), expecting the ECP5-25F IDCODE 0x41111043. On a
 * non-Lattice part this fails and the firmware falls back to its Xilinx path.
 *
 * Once LSC_BITSTREAM_BURST (0x7A) is seen, the device also parses the ECP5
 * configuration stream on the fly: preamble FFFFFFBDB3, VERIFY_ID (E2) with
 * the 0x41111043 IDCODE and LSC_PROG_INCR_RTI (82) with its frame count.
 * This is transport/configuration interpretation only — no configured logic
 * (audio routing) is modelled, except the AES50 receive mailboxes through
 * which the firmware learns what is connected to its two AES50 ports.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_SSI_X32_FPGA_H
#define HW_SSI_X32_FPGA_H

#include "hw/ssi/ssi.h"

#define TYPE_X32_FPGA "x32-fpga"
OBJECT_DECLARE_SIMPLE_TYPE(X32FpgaState, X32_FPGA)

#define X32_FPGA_AES50_SLOT_WORDS 0x100

struct X32FpgaState {
    SSIPeripheral parent_obj;

    uint8_t idcode[4];
    int id_count;      /* bytes into the READ_ID response */
    bool in_read_id;
    uint8_t last_cmd;
    uint32_t cfg_bytes; /* bytes accepted in configuration mode */

    /* ECP5 bitstream interpretation (active after 0x7A). */
    /* Firmware packs one bitstream byte per 32-bit SPI word: the useful byte
     * is followed by three zero bytes, so the phase (0..3) must be recovered
     * before the ECP5 stream can be read. */
    uint8_t bs_lane[4][5];  /* rolling 5-byte window for each phase */
    int bs_phase;           /* -1 until the preamble identifies the phase */
    uint32_t bs_byte_idx;   /* raw bytes since LSC_BITSTREAM_BURST */
    bool in_bitstream;
    bool preamble_seen;
    bool idcode_seen;
    int bs_seq_state;       /* byte-sequence matcher position */
    uint32_t bs_frames;     /* frame count from LSC_PROG_INCR_RTI info */
    uint32_t bs_bytes;      /* total bitstream bytes seen */
    bool configured;

    /* LSC_READ_STATUS response (ECP5 sysCONFIG: DONE is bit 8). */
    bool in_stat_read;
    int stat_count;

    /* Configured-logic protocol: 32-bit words on CSPI2 after bitstream load.
     * Firmware scans 16 registers (0x000600NN, opcodes 0xC0..0xCF) and
     * writes a routing table at 0x000700NN. */
    uint32_t rt_word;           /* 4-byte assembler for runtime words */
    int rt_byte_idx;
    uint32_t fpga_regs[16];
    uint32_t fpga_table[512];
    uint32_t reg_scans;
    uint32_t table_writes;

    /* Routing write framing: [0x00000001, 0x0007xxxx, 0x00000000, value].
     * After an address word matching 0x0007xxxx we skip one zero word and
     * forward the next word as the routing value to the DSP co-sim server. */
    bool route_pend;
    int route_skip;
    uint32_t route_addr;
    uint32_t route_forwarded;
    uint8_t spi_byte_pos;
    uint8_t wr_phase;

    /*
     * AES50 receive mailboxes, port A at 0x40000 and port B at 0x50000: two
     * packet slots each at +0x2000 and +0x2100, their full bits at +0x3002
     * (write 1 to clear).  Bits 2 and 3 of register 0xF: port A / B is down.
     */
    uint32_t aes50_down;
    uint32_t aes50_rx[2][2][X32_FPGA_AES50_SLOT_WORDS];
    uint32_t aes50_full[2];
    uint32_t aes50_addr;        /* register of the access in progress */
    uint32_t rd_value;          /* shifted out with the data word of a read */
    uint8_t aes50_in[8 + 4 * X32_FPGA_AES50_SLOT_WORDS];
    uint32_t aes50_in_len;
};

#endif
