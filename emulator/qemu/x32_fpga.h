/*
 * Lattice ECP5 SPI configuration/status slave for the X32 FPGA bus.
 *
 * At boot the stock firmware resets the FPGA (GPIO) and issues LSC_READ_ID
 * (0xE0 + 7 dummy bytes), expecting the ECP5-25F IDCODE 0x41111043. On a
 * non-Lattice part this fails and the firmware falls back to its Xilinx path.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_SSI_X32_FPGA_H
#define HW_SSI_X32_FPGA_H

#include "hw/ssi/ssi.h"

#define TYPE_X32_FPGA "x32-fpga"
OBJECT_DECLARE_SIMPLE_TYPE(X32FpgaState, X32_FPGA)

struct X32FpgaState {
    SSIPeripheral parent_obj;

    uint8_t idcode[4];
    int id_count;      /* bytes into the READ_ID response */
    bool in_read_id;
    uint8_t last_cmd;
    uint32_t cfg_bytes; /* bytes accepted in configuration mode */
};

#endif
