/*
 * SHARC (ADSP-2137x) SPI slave stub and live dual-SHARC socket bridge for
 * the X32 DSP bus (CSPI1).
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

    /* Runtime FIQ frame state (for read replies). */
    uint32_t frame_state;   /* 0 idle, 1 magic seen, 2 HDR seen, 3 payload */
    bool frame_read;        /* HDR bit30 clear => read frame */
    uint32_t frame_addr;    /* HDR bits 19:0 */
    uint32_t frame_count;   /* COUNT word */
    uint32_t frame_idx;     /* words consumed in the current frame */
};

/* Live co-simulation UNIX socket bridge (enabled when X32_DSP_SOCK is set). */
bool x32_dsp_sock_enabled(void);
uint32_t x32_dsp_sock_exchange(uint8_t cs, uint32_t tx_word, int64_t t_ns);
/* Forward a FPGA routing-table write (addr 0x0007xxxx, value) as a cs=2 packet. */
void x32_dsp_sock_fpga_route(uint32_t addr, uint32_t val);
/* Forward an expansion-card UART3 control event (e.g. X-USB mode/rate/reset) as cs=3. */
void x32_dsp_sock_card_ctl(uint16_t subcmd, uint32_t val);
/*
 * Second connection to the same endpoint: what the two AES50 ports received
 * from their stage boxes.  Never blocks; returns the bytes read, 0 when there
 * are none (also with a server that does not serve this connection).
 */
size_t x32_dsp_sock_aes50_recv(void *buf, size_t len);

#endif
