/*
 * SHARC (ADSP-2137x) SPI slave stub for the X32 DSP bus.
 *
 * The stock firmware boots each DSP by streaming the LDR image over CSPI1
 * (the DSPs' SPI slave boot mode) and then performs a 6-word handshake:
 *
 *   TX: FEDCBA98 0009800C 00000002 00000000 00000000 00000000
 *   RX: 00000000 00000000 00000000 00000000 00000000 0000073E
 *
 * A real SHARC's boot kernel prepares each response word after receiving the
 * previous one, so the response lags the request by one word. This stub
 * reproduces that behaviour: it answers the handshake magic (RX word 5) with
 * 0x73E, returns zero otherwise, and ignores the LDR image stream.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_SSI_X32_DSP_H
#define HW_SSI_X32_DSP_H

#include "hw/ssi/ssi.h"

#define TYPE_X32_DSP "x32-dsp"
OBJECT_DECLARE_SIMPLE_TYPE(X32DspState, X32_DSP)

struct X32DspState {
    SSIPeripheral parent_obj;

    uint32_t cur_word;  /* TX word being assembled */
    int byte_idx;       /* bytes into the current word */
    uint32_t resp;      /* response word shifted out on the next transfer */
    bool handshake;     /* inside a boot handshake sequence */
    int hs_count;       /* words seen since the magic */
    uint32_t words;     /* total words received (debug) */
    bool booted;        /* handshake completed for the current image */
    uint32_t rt_words;  /* words received since the handshake (debug) */
};

#endif
