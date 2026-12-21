#!/usr/bin/env python3
"""Implement X32 UART2 (surface MCUs + live X32_SURFACE_SOCK bridge) and
UART3 (expansion/card/AES50 boards) in QEMU's i.MX serial controller.

Hardware protocol (from dcpapp.bin):
1. UART3 (0x5000C000, IRQ 18 — libs/hw/hw_converters.cpp, hw_clocking.cpp, hw_p16.cpp):
   - ASCII frames: '*<id><payload>#'
   - Probe at 0x801363d4 sends '*<id>I#' for id in 0..5, 8 matching Board #1..6, #12:
     expects reply '*<id><NAME>:<VER>#' -> calls set_board_version(board_id, "<name> <ver>").
   - Clock status poll at 0x8012e900 / 0x8012e954 expects '*8YY#' when queried with '*8...#'.

2. UART2 (0x43F94000, IRQ 32 — surface/surface.cpp, app/surface/x32/surface_x32.cpp):
   - Binary frames: 0xFE, (0x80 | board_id), cmd, subcmd, payload..., 0xFE, chk
     (with 0xFE byte-stuffed as 0xFE 0xFF in cmd/subcmd/payload, and
     chk = (0xFE - board_id - cmd - subcmd - len(payload) - sum(payload)) & 0x7F).
   - Version query at 0x801054f4 -> 0x801423d4 sends cmd=0x42 ('B'), subcmd=0x00, len=0
     to board_id in {0 (userctrl -> Board #7), 1 (chedit -> Board #8),
     4 (fader_l -> Board #9), 5 (fader_m -> Board #10), 8 (fader_r -> Board #11)}.
   - Reply frame: cmd=0x42, subcmd=0x00, 4-byte payload [board_id|0x80, rev_char, major, minor]
     matching corefs binary/<name>_<rev>.bin header at offset 0x28..0x2B so the firmware
     formats "%s %c%d.%d", calls set_board_version(7..11), and skips firmware reflashing.
   - Bidirectional socket (`X32_SURFACE_SOCK=/path/to/surface.sock`):
     when set, opens an AF_UNIX SOCK_STREAM listener that injects external 0xFE
     surface events (fader 'f', button 'b', encoder 'e') into UART2 RX, streams
     ARM-emitted UART2 TX frames through a 32 KB non-blocking ring buffer, and
     caches/replays latest motor fader/LED/ring/scribble state on client connect.
"""
import os
import pathlib
import sys

Q = pathlib.Path(os.environ.get("QEMU_DIR", "/root/qemu"))


def replace(path, old, new):
    p = Q / path
    t = p.read_text()
    if new in t:
        print(f"  {path}: already patched")
        return
    if old not in t:
        print(f"FATAL: pattern not found in {path}")
        sys.exit(1)
    p.write_text(t.replace(old, new, 1))
    print(f"  {path}: patched")


# 1. State fields in include/hw/char/imx_serial.h
replace("include/hw/char/imx_serial.h",
        """    qemu_irq irq;
    CharBackend chr;
};""",
        """    qemu_irq irq;
    CharBackend chr;

    /* X32 UART2 / UART3 board bus responder & live surface socket state */
    uint8_t x32_tx_buf[512];
    uint32_t x32_tx_len;
    bool x32_tx_in_frame;
    bool x32_tx_esc;
    bool x32_tx_overflow;
    uint8_t x32_tx_last_board;
    uint8_t x32_rx_buf[64];
    uint32_t x32_rx_len;
    bool x32_rx_in_frame;
    bool x32_rx_esc;
    uint8_t x32_rx_last_board;
    bool x32_surf_inited;
    intptr_t x32_surf_listen_fd;
    intptr_t x32_surf_client_fd;
    void *x32_surf_poll_timer;
    uint8_t x32_surf_inq[4096];
    uint32_t x32_surf_inq_rd;
    uint32_t x32_surf_inq_wr;
    bool x32_surf_rx_armed;
    uint8_t x32_surf_outq[32768];
    uint32_t x32_surf_outq_rd;
    uint32_t x32_surf_outq_wr;
    bool x32_surf_want_write;
    uint16_t x32_cache_fader[25];
    bool x32_cache_fader_valid[25];
    uint8_t x32_cache_led[16][128];
    uint8_t x32_cache_led_valid[16][128];
    uint16_t x32_cache_ring[2][32];
    uint8_t x32_cache_ring_valid[2][32];
    uint8_t x32_cache_scrib[29][128];
    uint8_t x32_cache_scrib_len[29];
    uint8_t x32_cache_bright;
    uint8_t x32_cache_bright_board;
    uint8_t x32_cache_contrast;
    uint8_t x32_cache_contrast_board;
    bool x32_cache_bright_valid;
    bool x32_cache_contrast_valid;
    /* UART3 xlr8 preamp state (boards 0..3, 8 ch each) from *<id>G...# */
    uint8_t x32_preamp_pad[4][8];
    uint8_t x32_preamp_range[4][8];
    uint8_t x32_preamp_step[4][8];
    uint8_t x32_preamp_48v[4][8];
    bool x32_preamp_valid[4][8];
};""")

# 2. Cross-platform socket + main-loop headers in hw/char/imx_serial.c
replace("hw/char/imx_serial.c",
        """#include "qemu/fifo32.h"
#include "trace.h"
""",
        """#include "qemu/fifo32.h"
#include "qemu/main-loop.h"
#include "qemu/timer.h"
#include "hw/ssi/x32_dsp.h"
#include "trace.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#define X32_SURF_BAD_SOCK ((intptr_t)INVALID_SOCKET)
#define x32_surf_close_fd(fd) closesocket((SOCKET)(fd))
#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#define X32_SURF_BAD_SOCK ((intptr_t)-1)
#define x32_surf_close_fd(fd) close((int)(fd))
#endif
""")

# 3. Responder + X32_SURFACE_SOCK logic in hw/char/imx_serial.c
HELPER_CODE = """
static void imx_put_data(void *opaque, uint32_t value);
static void x32_surface_read(void *opaque);
static void x32_surface_write(void *opaque);

static bool x32_surf_wouldblock(void)
{
#ifdef _WIN32
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINTR;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
#endif
}

static void x32_surf_set_nonblock(intptr_t fd)
{
#ifdef _WIN32
    u_long one = 1;
    ioctlsocket((SOCKET)fd, FIONBIO, &one);
#else
    int flags = fcntl((int)fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl((int)fd, F_SETFL, flags | O_NONBLOCK);
    }
#endif
}

static void x32_surface_update_handlers(IMXSerialState *s)
{
#ifndef _WIN32
    if (s->x32_surf_client_fd == X32_SURF_BAD_SOCK) {
        return;
    }
    uint32_t used = (s->x32_surf_inq_wr - s->x32_surf_inq_rd) & 4095u;
    bool want_read = (used < 4095u);
    s->x32_surf_rx_armed = want_read;
    qemu_set_fd_handler((int)s->x32_surf_client_fd,
                        want_read ? x32_surface_read : NULL,
                        s->x32_surf_want_write ? x32_surface_write : NULL,
                        s);
#else
    (void)s;
#endif
}

static void x32_surface_close_client(IMXSerialState *s)
{
    if (s->x32_surf_client_fd != X32_SURF_BAD_SOCK) {
#ifndef _WIN32
        qemu_set_fd_handler((int)s->x32_surf_client_fd, NULL, NULL, NULL);
#endif
        x32_surf_close_fd(s->x32_surf_client_fd);
        s->x32_surf_client_fd = X32_SURF_BAD_SOCK;
    }
    s->x32_surf_inq_rd = 0;
    s->x32_surf_inq_wr = 0;
    s->x32_surf_rx_armed = false;
    s->x32_surf_outq_rd = 0;
    s->x32_surf_outq_wr = 0;
    s->x32_surf_want_write = false;
}

static uint32_t x32_surface_outq_free(const IMXSerialState *s)
{
    uint32_t used = (s->x32_surf_outq_wr - s->x32_surf_outq_rd) & 32767u;
    return 32767u - used;
}

static void x32_surface_outq_push_byte(IMXSerialState *s, uint8_t b)
{
    uint32_t next = (s->x32_surf_outq_wr + 1u) & 32767u;
    if (next == s->x32_surf_outq_rd) {
        return;
    }
    s->x32_surf_outq[s->x32_surf_outq_wr] = b;
    s->x32_surf_outq_wr = next;
}

static void x32_surface_outq_push_stuffed(IMXSerialState *s, uint8_t b)
{
    x32_surface_outq_push_byte(s, b);
    if (b == 0xfe) {
        x32_surface_outq_push_byte(s, 0xff);
    }
}

static void x32_surface_outq_push_frame(IMXSerialState *s, uint8_t board_id,
                                        uint8_t cmd, uint8_t subcmd,
                                        const uint8_t *payload, uint32_t plen)
{
    /* Compute exact stuffed frame length so partial frames are never written. */
    uint32_t need = 4u + (cmd == 0xfe ? 2u : 1u) + (subcmd == 0xfe ? 2u : 1u);
    for (uint32_t i = 0; i < plen; i++) {
        need += (payload[i] == 0xfe) ? 2u : 1u;
    }
    if (need > x32_surface_outq_free(s)) {
        return;
    }
    uint32_t acc = 0xfe - (board_id & 0x0f) - cmd - subcmd - plen;
    x32_surface_outq_push_byte(s, 0xfe);
    x32_surface_outq_push_byte(s, 0x80 | (board_id & 0x0f));
    x32_surface_outq_push_stuffed(s, cmd);
    x32_surface_outq_push_stuffed(s, subcmd);
    for (uint32_t i = 0; i < plen; i++) {
        uint8_t b = payload[i];
        acc -= b;
        x32_surface_outq_push_stuffed(s, b);
    }
    x32_surface_outq_push_byte(s, 0xfe);
    x32_surface_outq_push_byte(s, acc & 0x7f);
}

static void x32_surface_outq_flush(IMXSerialState *s)
{
    if (s->x32_surf_client_fd == X32_SURF_BAD_SOCK) {
        s->x32_surf_outq_rd = 0;
        s->x32_surf_outq_wr = 0;
        s->x32_surf_want_write = false;
        return;
    }
    while (s->x32_surf_outq_rd != s->x32_surf_outq_wr) {
        uint32_t rd = s->x32_surf_outq_rd;
        uint32_t wr = s->x32_surf_outq_wr;
        uint32_t chunk = (wr > rd) ? (wr - rd) : (32768u - rd);
#ifdef _WIN32
        int n = send((SOCKET)s->x32_surf_client_fd,
                     (const char *)&s->x32_surf_outq[rd], (int)chunk, 0);
#elif defined(MSG_NOSIGNAL)
        ssize_t n = send((int)s->x32_surf_client_fd, &s->x32_surf_outq[rd],
                         chunk, MSG_DONTWAIT | MSG_NOSIGNAL);
#else
        ssize_t n = send((int)s->x32_surf_client_fd, &s->x32_surf_outq[rd],
                         chunk, 0);
#endif
        if (n > 0) {
            s->x32_surf_outq_rd = (rd + (uint32_t)n) & 32767u;
        } else if (n < 0 && x32_surf_wouldblock()) {
            if (!s->x32_surf_want_write) {
                s->x32_surf_want_write = true;
                x32_surface_update_handlers(s);
            }
            return;
        } else {
            x32_surface_close_client(s);
            return;
        }
    }
    if (s->x32_surf_want_write && s->x32_surf_client_fd != X32_SURF_BAD_SOCK) {
        s->x32_surf_want_write = false;
        x32_surface_update_handlers(s);
    }
}

static void x32_surface_write(void *opaque)
{
    x32_surface_outq_flush((IMXSerialState *)opaque);
}

static int x32_surface_map_strip(uint8_t board_id, uint8_t slot)
{
    if (board_id == 4 && slot < 8) {
        return slot;
    }
    if (board_id == 5 && slot < 8) {
        return 8 + slot;
    }
    if (board_id == 8 && slot < 9) {
        return 16 + slot;
    }
    return -1;
}

static void x32_surface_cache_record(IMXSerialState *s, uint8_t board_id,
                                     uint8_t cmd, uint8_t subcmd,
                                     const uint8_t *payload, uint32_t plen)
{
    if (cmd == 'F') {
        for (uint32_t i = 0; i + 1 < plen; i += 2) {
            int strip = x32_surface_map_strip(board_id,
                                              (uint8_t)(subcmd + (i / 2)));
            if (strip >= 0 && strip < 25) {
                s->x32_cache_fader[strip] =
                    (uint16_t)(payload[i] | (payload[i + 1] << 8));
                s->x32_cache_fader_valid[strip] = true;
            }
        }
    } else if (cmd == 'L' && subcmd == 0x80 && board_id < 16) {
        for (uint32_t i = 0; i < plen; i++) {
            uint8_t b = payload[i];
            uint8_t code = b & 0x7f;
            s->x32_cache_led[board_id][code] = (b & 0x80) ? 1 : 0;
            s->x32_cache_led_valid[board_id][code] = 1;
        }
    } else if (cmd == 'R' && board_id < 2 && subcmd < 32 && plen >= 2) {
        s->x32_cache_ring[board_id][subcmd] =
            (uint16_t)(payload[0] | (payload[1] << 8));
        s->x32_cache_ring_valid[board_id][subcmd] = 1;
    } else if (cmd == 'D') {
        int idx = x32_surface_map_strip(board_id, subcmd);
        if (idx < 0 && board_id == 0 && subcmd < 4) {
            idx = 25 + subcmd;
        }
        if (idx >= 0 && idx < 29 && plen <= sizeof(s->x32_cache_scrib[0])) {
            if (plen > 0) {
                memcpy(s->x32_cache_scrib[idx], payload, plen);
            }
            s->x32_cache_scrib_len[idx] = (uint8_t)plen;
        }
    } else if (cmd == 'C' && plen >= 1) {
        if (subcmd == 0x42) {
            s->x32_cache_bright = payload[0];
            s->x32_cache_bright_board = board_id;
            s->x32_cache_bright_valid = true;
        } else if (subcmd == 0x43) {
            s->x32_cache_contrast = payload[0];
            s->x32_cache_contrast_board = board_id;
            s->x32_cache_contrast_valid = true;
        }
    }
}

static void x32_surface_replay_cache(IMXSerialState *s)
{
    static const uint8_t led_boards[5] = { 0, 1, 4, 5, 8 };

    for (int i = 0; i < 25; i++) {
        if (!s->x32_cache_fader_valid[i]) {
            continue;
        }
        uint8_t brd = (i < 8) ? 4 : (i < 16 ? 5 : 8);
        uint8_t slot = (uint8_t)((i < 8) ? i : (i < 16 ? i - 8 : i - 16));
        uint8_t pl[2] = {
            (uint8_t)(s->x32_cache_fader[i] & 0xff),
            (uint8_t)((s->x32_cache_fader[i] >> 8) & 0xff),
        };
        x32_surface_outq_push_frame(s, brd, 'F', slot, pl, 2);
    }

    for (int i = 0; i < 29; i++) {
        if (s->x32_cache_scrib_len[i] == 0) {
            continue;
        }
        uint8_t brd = 0, sub = 0;
        if (i < 8) {
            brd = 4;
            sub = (uint8_t)i;
        } else if (i < 16) {
            brd = 5;
            sub = (uint8_t)(i - 8);
        } else if (i < 25) {
            brd = 8;
            sub = (uint8_t)(i - 16);
        } else {
            brd = 0;
            sub = (uint8_t)(i - 25);
        }
        x32_surface_outq_push_frame(s, brd, 'D', sub,
                                    s->x32_cache_scrib[i],
                                    s->x32_cache_scrib_len[i]);
    }

    for (int bi = 0; bi < 5; bi++) {
        uint8_t brd = led_boards[bi];
        uint8_t batch[64];
        uint32_t n = 0;
        for (int code = 0; code < 128; code++) {
            if (!s->x32_cache_led_valid[brd][code]) {
                continue;
            }
            batch[n++] = (uint8_t)(code | (s->x32_cache_led[brd][code] ? 0x80 : 0x00));
            if (n == sizeof(batch)) {
                x32_surface_outq_push_frame(s, brd, 'L', 0x80, batch, n);
                n = 0;
            }
        }
        if (n > 0) {
            x32_surface_outq_push_frame(s, brd, 'L', 0x80, batch, n);
        }
    }

    for (uint8_t brd = 0; brd < 2; brd++) {
        for (uint8_t sub = 0; sub < 32; sub++) {
            if (!s->x32_cache_ring_valid[brd][sub]) {
                continue;
            }
            uint16_t v = s->x32_cache_ring[brd][sub];
            uint8_t pl[2] = { (uint8_t)(v & 0xff), (uint8_t)((v >> 8) & 0xff) };
            x32_surface_outq_push_frame(s, brd, 'R', sub, pl, 2);
        }
    }

    if (s->x32_cache_bright_valid) {
        x32_surface_outq_push_frame(s, s->x32_cache_bright_board, 'C', 0x42,
                                    &s->x32_cache_bright, 1);
    }
    if (s->x32_cache_contrast_valid) {
        x32_surface_outq_push_frame(s, s->x32_cache_contrast_board, 'C', 0x43,
                                    &s->x32_cache_contrast, 1);
    }

    x32_surface_outq_flush(s);
}

static void x32_surface_pump_rx(IMXSerialState *s)
{
    if (!(s->ucr2 & UCR2_RXEN)) {
        return;
    }
    while (s->x32_surf_inq_rd != s->x32_surf_inq_wr &&
           fifo32_num_free(&s->rx_fifo) > 0) {
        uint8_t b = s->x32_surf_inq[s->x32_surf_inq_rd];
        s->x32_surf_inq_rd = (s->x32_surf_inq_rd + 1u) & 4095u;
        imx_put_data(s, b);
        if (b == 0xfe && !s->x32_rx_esc) {
            s->x32_rx_esc = true;
            continue;
        }
        if (s->x32_rx_esc) {
            s->x32_rx_esc = false;
            if (b == 0xff) {
                if (s->x32_rx_in_frame &&
                    s->x32_rx_len < sizeof(s->x32_rx_buf)) {
                    s->x32_rx_buf[s->x32_rx_len++] = 0xfe;
                }
            } else if (b & 0x80) {
                s->x32_rx_last_board = b & 0x0f;
                s->x32_rx_in_frame = true;
                s->x32_rx_buf[0] = s->x32_rx_last_board;
                s->x32_rx_len = 1;
            } else {
                if (s->x32_rx_in_frame && s->x32_rx_len >= 3) {
                    uint8_t r_brd = s->x32_rx_buf[0];
                    uint8_t r_cmd = s->x32_rx_buf[1];
                    uint8_t r_sub = s->x32_rx_buf[2];
                    if (r_cmd == 'f') {
                        x32_surface_cache_record(s, r_brd, 'F', r_sub,
                                                 &s->x32_rx_buf[3],
                                                 s->x32_rx_len - 3);
                    }
                }
                s->x32_rx_in_frame = false;
                s->x32_rx_len = 0;
            }
            continue;
        }
        if (!s->x32_rx_in_frame && s->x32_rx_last_board <= 0x0f) {
            s->x32_rx_in_frame = true;
            s->x32_rx_buf[0] = s->x32_rx_last_board;
            s->x32_rx_buf[1] = b;
            s->x32_rx_len = 2;
        } else if (s->x32_rx_in_frame &&
                   s->x32_rx_len < sizeof(s->x32_rx_buf)) {
            s->x32_rx_buf[s->x32_rx_len++] = b;
        }
    }
    if (!s->x32_surf_rx_armed) {
        x32_surface_update_handlers(s);
    }
}

static void x32_surface_read(void *opaque)
{
    IMXSerialState *s = (IMXSerialState *)opaque;
    uint8_t buf[256];
    uint32_t used;
    int space;
    intptr_t n;

    if (s->x32_surf_client_fd == X32_SURF_BAD_SOCK) {
        return;
    }
    used = (s->x32_surf_inq_wr - s->x32_surf_inq_rd) & 4095u;
    space = (int)(4095u - used);
    if (space <= 0) {
        x32_surface_update_handlers(s);
        return;
    }
    if (space > (int)sizeof(buf)) {
        space = (int)sizeof(buf);
    }
#ifdef _WIN32
    n = recv((SOCKET)s->x32_surf_client_fd, (char *)buf, space, 0);
#else
    n = recv((int)s->x32_surf_client_fd, buf, (size_t)space, 0);
#endif
    if (n < 0) {
        if (x32_surf_wouldblock()) {
            return;
        }
        x32_surface_close_client(s);
        return;
    }
    if (n == 0) {
        x32_surface_close_client(s);
        return;
    }
    for (intptr_t i = 0; i < n; i++) {
        s->x32_surf_inq[s->x32_surf_inq_wr] = buf[i];
        s->x32_surf_inq_wr = (s->x32_surf_inq_wr + 1u) & 4095u;
    }
    x32_surface_pump_rx(s);
    x32_surface_update_handlers(s);
}

static void x32_surface_accept(void *opaque)
{
    IMXSerialState *s = (IMXSerialState *)opaque;
#ifdef _WIN32
    SOCKET raw = accept((SOCKET)s->x32_surf_listen_fd, NULL, NULL);
    if (raw == INVALID_SOCKET) {
        return;
    }
    intptr_t fd = (intptr_t)raw;
#else
    intptr_t fd = accept((int)s->x32_surf_listen_fd, NULL, NULL);
    if (fd < 0) {
        return;
    }
#endif
    x32_surface_close_client(s);
    x32_surf_set_nonblock(fd);
    {
        int one = 1;
        struct sockaddr_storage ss;
        socklen_t sslen = sizeof(ss);
        if (getsockname((int)fd, (struct sockaddr *)&ss, &sslen) == 0 &&
            (ss.ss_family == AF_INET || ss.ss_family == AF_INET6)) {
#ifdef _WIN32
            setsockopt((SOCKET)fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
#else
            setsockopt((int)fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#endif
        }
#ifdef SO_NOSIGPIPE
        setsockopt((int)fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    }
    s->x32_surf_client_fd = fd;
    x32_surface_update_handlers(s);
    if (s->iomem.addr == 0x43f94000) {
        x32_surface_replay_cache(s);
    }
}

#ifdef _WIN32
static void x32_surface_win32_poll(void *opaque)
{
    IMXSerialState *s = (IMXSerialState *)opaque;
    if (s->x32_surf_listen_fd != X32_SURF_BAD_SOCK) {
        x32_surface_accept(s);
    }
    if (s->iomem.addr == 0x50008000) {
        /* UART4 (MIDI DIN): raw byte bridge via X32_MIDI_SOCK. */
        while (s->x32_surf_inq_rd != s->x32_surf_inq_wr &&
               !fifo32_is_full(&s->rx_fifo)) {
            uint8_t mb = s->x32_surf_inq[s->x32_surf_inq_rd];
            s->x32_surf_inq_rd = (s->x32_surf_inq_rd + 1u) & 4095u;
            imx_put_data(s, mb);
        }
        return;
    }
    if (s->x32_surf_client_fd != X32_SURF_BAD_SOCK) {
        x32_surface_read(s);
        if (s->x32_surf_want_write) {
            x32_surface_outq_flush(s);
        }
    }
    if (s->x32_surf_poll_timer) {
        timer_mod((QEMUTimer *)s->x32_surf_poll_timer,
                  qemu_clock_get_ms(QEMU_CLOCK_REALTIME) + 5);
    }
}
#endif

static void x32_surface_ensure_init(IMXSerialState *s)
{
    const char *path;

    if (s->x32_surf_inited) {
        return;
    }
    s->x32_surf_inited = true;
    s->x32_surf_listen_fd = X32_SURF_BAD_SOCK;
    s->x32_surf_client_fd = X32_SURF_BAD_SOCK;
    path = (s->iomem.addr == 0x50008000) ? getenv("X32_MIDI_SOCK")
                                       : getenv("X32_SURFACE_SOCK");
    if (!path || !path[0]) {
        return;
    }
#ifdef _WIN32
    {
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
    }
#endif

    if (strncmp(path, "tcp:", 4) == 0 ||
        (strchr(path, ':') != NULL &&
         !(((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
           path[1] == ':' && (path[2] == '\\\\' || path[2] == '/')))) {
        const char *spec = (strncmp(path, "tcp:", 4) == 0) ? (path + 4) : path;
        const char *colon = strrchr(spec, ':');
        if (!colon || !colon[1]) {
            return;
        }
        char host[256];
        size_t hlen = (size_t)(colon - spec);
        if (hlen == 0) {
            strcpy(host, "127.0.0.1");
        } else {
            if (hlen >= sizeof(host)) {
                hlen = sizeof(host) - 1;
            }
            memcpy(host, spec, hlen);
            host[hlen] = '\\0';
        }
        struct addrinfo hints, *res = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_flags = AI_PASSIVE;
        if (getaddrinfo(host, colon + 1, &hints, &res) != 0 || !res) {
            return;
        }
#ifdef _WIN32
        SOCKET raw = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        intptr_t fd = (raw == INVALID_SOCKET) ? X32_SURF_BAD_SOCK : (intptr_t)raw;
#else
        intptr_t fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
#endif
        if (fd == X32_SURF_BAD_SOCK) {
            freeaddrinfo(res);
            return;
        }
        int one = 1;
#ifdef _WIN32
        setsockopt((SOCKET)fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof(one));
#else
        setsockopt((int)fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#endif
        x32_surf_set_nonblock(fd);
#ifdef _WIN32
        if (bind((SOCKET)fd, res->ai_addr, (int)res->ai_addrlen) != 0 ||
            listen((SOCKET)fd, 2) != 0) {
#else
        if (bind((int)fd, res->ai_addr, res->ai_addrlen) != 0 ||
            listen((int)fd, 2) != 0) {
#endif
            freeaddrinfo(res);
            x32_surf_close_fd(fd);
            return;
        }
        freeaddrinfo(res);
        s->x32_surf_listen_fd = fd;
#ifdef _WIN32
        s->x32_surf_poll_timer = timer_new_ms(QEMU_CLOCK_REALTIME, x32_surface_win32_poll, s);
        timer_mod((QEMUTimer *)s->x32_surf_poll_timer,
                  qemu_clock_get_ms(QEMU_CLOCK_REALTIME) + 5);
#else
        qemu_set_fd_handler((int)fd, x32_surface_accept, NULL, s);
#endif
        return;
    }

#ifndef _WIN32
    {
        struct sockaddr_un sa;
        if (strlen(path) >= sizeof(sa.sun_path)) {
            return;
        }
        unlink(path);
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) {
            return;
        }
        x32_surf_set_nonblock(fd);
        memset(&sa, 0, sizeof(sa));
        sa.sun_family = AF_UNIX;
        strncpy(sa.sun_path, path, sizeof(sa.sun_path) - 1);
        if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 ||
            listen(fd, 2) != 0) {
            close(fd);
            return;
        }
        s->x32_surf_listen_fd = fd;
        qemu_set_fd_handler(fd, x32_surface_accept, NULL, s);
    }
#endif
}

static void x32_uart_push_str(IMXSerialState *s, const char *str)
{
    size_t len = strlen(str);
    if (fifo32_num_free(&s->rx_fifo) < len) {
        return;
    }
    while (*str) {
        imx_put_data(s, (uint8_t)*str++);
    }
}

static void x32_uart2_send_frame(IMXSerialState *s, uint8_t board_id,
                                 uint8_t cmd, uint8_t subcmd,
                                 const uint8_t *payload, uint32_t plen)
{
    /* Worst-case stuffed length: 2 hdr + 2 cmd + 2 sub + 2*plen + 2 trail */
    uint32_t need = 8u + plen * 2u;
    if (fifo32_num_free(&s->rx_fifo) < need) {
        return;
    }
    uint32_t acc = 0xfe - (board_id & 0x0f) - cmd - subcmd - plen;
    imx_put_data(s, 0xfe);
    imx_put_data(s, 0x80 | (board_id & 0x0f));
    imx_put_data(s, cmd);
    if (cmd == 0xfe) {
        imx_put_data(s, 0xff);
    }
    imx_put_data(s, subcmd);
    if (subcmd == 0xfe) {
        imx_put_data(s, 0xff);
    }
    for (uint32_t i = 0; i < plen; i++) {
        uint8_t b = payload[i];
        acc -= b;
        imx_put_data(s, b);
        if (b == 0xfe) {
            imx_put_data(s, 0xff);
        }
    }
    imx_put_data(s, 0xfe);
    imx_put_data(s, acc & 0x7f);
}

static void x32_uart_handle_tx(IMXSerialState *s, uint8_t ch)
{
    hwaddr base = s->iomem.addr;
    static int raw_mode = -1;

    if (raw_mode < 0) {
        raw_mode = (getenv("X32_UART_RAW") != NULL) ? 1 : 0;
    }
    if (raw_mode) {
        return;
    }

    if (base == 0x5000c000) {
        /* UART3: expansion / converter / AES50 / card ASCII bus (*...#) */
        if (ch == '*') {
            s->x32_tx_in_frame = true;
            s->x32_tx_len = 0;
            return;
        }
        if (!s->x32_tx_in_frame) {
            return;
        }
        if (ch == '#') {
            s->x32_tx_in_frame = false;
            s->x32_tx_buf[s->x32_tx_len] = 0;
            if (s->x32_tx_len == 2 && s->x32_tx_buf[1] == 'I') {
                uint8_t id = s->x32_tx_buf[0];
                switch (id) {
                case '0': x32_uart_push_str(s, "*0XLR8:A1.0#"); break;
                case '1': x32_uart_push_str(s, "*1XLR8:A1.0#"); break;
                case '2': x32_uart_push_str(s, "*2XLR8:A1.0#"); break;
                case '3': x32_uart_push_str(s, "*3XLR8:A1.0#"); break;
                case '4': x32_uart_push_str(s, "*4AUX:A1.0#"); break;
                case '5': x32_uart_push_str(s, "*5AES50:A1.0#"); break;
                case '8': {
                    const char *cid = getenv("X32_CARD_ID");
                    if (cid && cid[0]) {
                        /* Explicit empty-slot mode: suppress *8I reply */
                        if (g_ascii_strcasecmp(cid, "NONE") == 0 ||
                            g_ascii_strcasecmp(cid, "EMPTY") == 0) {
                            break;
                        }
                        char cbuf[64];
                        if (strchr(cid, ':') != NULL) {
                            snprintf(cbuf, sizeof(cbuf), "*8%.48s#", cid);
                        } else if (g_ascii_strcasecmp(cid, "X-USB") == 0 ||
                                   g_ascii_strcasecmp(cid, "DN32-USB") == 0) {
                            snprintf(cbuf, sizeof(cbuf), "*8%.40s:A10#", cid);
                        } else {
                            snprintf(cbuf, sizeof(cbuf), "*8%.40s:A1.0#", cid);
                        }
                        x32_uart_push_str(s, cbuf);
                    } else {
                        x32_uart_push_str(s, "*8X-USB:A10#");
                    }
                    break;
                }
                default: break;
                }
            } else if (s->x32_tx_len == 7 &&
                       s->x32_tx_buf[0] >= '0' && s->x32_tx_buf[0] <= '3' &&
                       s->x32_tx_buf[1] == 'G' &&
                       s->x32_tx_buf[2] >= '0' && s->x32_tx_buf[2] <= '7') {
                /* hw_converters.cpp preamp command: *<id>G<ch><d2><d3><d4><48v>#
                 * rev 1: d2=pad ('0'/'1'), d3=range ('0'/'1'), d4=step ('0'..'5')
                 * rev 2: d2='0', d3=tens, d4=ones (0..13)
                 */
                unsigned bid = (unsigned)(s->x32_tx_buf[0] - '0');
                unsigned ch_idx = (unsigned)(s->x32_tx_buf[2] - '0');
                s->x32_preamp_pad[bid][ch_idx] = (uint8_t)(s->x32_tx_buf[3] - '0');
                s->x32_preamp_range[bid][ch_idx] = (uint8_t)(s->x32_tx_buf[4] - '0');
                s->x32_preamp_step[bid][ch_idx] = (uint8_t)(s->x32_tx_buf[5] - '0');
                s->x32_preamp_48v[bid][ch_idx] = (uint8_t)(s->x32_tx_buf[6] - '0');
                s->x32_preamp_valid[bid][ch_idx] = true;
                {
                    uint32_t packed =
                        ((bid & 0x3u) << 24) |
                        ((ch_idx & 0x7u) << 16) |
                        (((uint32_t)s->x32_preamp_pad[bid][ch_idx] & 0xFu) << 12) |
                        (((uint32_t)s->x32_preamp_range[bid][ch_idx] & 0x3u) << 10) |
                        (((uint32_t)s->x32_preamp_step[bid][ch_idx] & 0x3Fu) << 4) |
                        ((uint32_t)s->x32_preamp_48v[bid][ch_idx] & 0x1u);
                    x32_dsp_sock_card_ctl(3, packed);
                }
            } else if (s->x32_tx_len >= 1 && s->x32_tx_buf[0] == '8') {
                /* Board #12 (AES50 / clocking / ALL 16 expansion card proxy):
                 * - *8R#                       : card reset (subcmd=0)
                 * - *8C<8|4|6><0..5>#          : X-USB / DN32-USB mode 0..5 (subcmd=1)
                 * - *8C<F|U><8|4|6><0..3>#     : X-UF / X-UFW FireWire/USB mode 0..3 (subcmd=2)
                 * - *8C<4|0..3><N|Y>#          : X-ADAT / DN32-ADAT clock+WC term (subcmd=4)
                 * - *8C<5|6><tx><rx><-|O|C|B># : X-MADI / DN32-MADI 56/64ch + src (subcmd=5)
                 * - *8C<8|4|6><0..5><C|U>#     : X-LIVE / X-UREC / DN32-LIVE / DN32-UREC (subcmd=6)
                 * - *8S# / *8...#              : sync status poll -> *8YY#
                 */
                if (s->x32_tx_len == 2 && s->x32_tx_buf[1] == 'R') {
                    x32_dsp_sock_card_ctl(0, 0);
                } else if (s->x32_tx_len == 4 && s->x32_tx_buf[1] == 'C' &&
                           (s->x32_tx_buf[2] == '8' || s->x32_tx_buf[2] == '4' || s->x32_tx_buf[2] == '6') &&
                           s->x32_tx_buf[3] >= '0' && s->x32_tx_buf[3] <= '5') {
                    uint32_t rate_code = (s->x32_tx_buf[2] == '4') ? 1u :
                                         (s->x32_tx_buf[2] == '6') ? 2u : 0u;
                    uint32_t mode = (uint32_t)(s->x32_tx_buf[3] - '0');
                    x32_dsp_sock_card_ctl(1, (rate_code << 8) | mode);
                } else if (s->x32_tx_len == 5 && s->x32_tx_buf[1] == 'C' &&
                           (s->x32_tx_buf[2] == 'F' || s->x32_tx_buf[2] == 'U') &&
                           (s->x32_tx_buf[3] == '8' || s->x32_tx_buf[3] == '4' || s->x32_tx_buf[3] == '6') &&
                           s->x32_tx_buf[4] >= '0' && s->x32_tx_buf[4] <= '3') {
                    uint32_t ifc = (s->x32_tx_buf[2] == 'U') ? 1u : 0u;
                    uint32_t rate_code = (s->x32_tx_buf[3] == '4') ? 1u :
                                         (s->x32_tx_buf[3] == '6') ? 2u : 0u;
                    uint32_t mode = (uint32_t)(s->x32_tx_buf[4] - '0');
                    x32_dsp_sock_card_ctl(2, (ifc << 16) | (rate_code << 8) | mode);
                } else if (s->x32_tx_len == 4 && s->x32_tx_buf[1] == 'C' &&
                           (s->x32_tx_buf[2] == '4' || (s->x32_tx_buf[2] >= '0' && s->x32_tx_buf[2] <= '3')) &&
                           (s->x32_tx_buf[3] == 'N' || s->x32_tx_buf[3] == 'Y')) {
                    uint32_t clk_mode = (uint32_t)(s->x32_tx_buf[2] - '0');
                    uint32_t wc_term = (s->x32_tx_buf[3] == 'Y') ? 1u : 0u;
                    x32_dsp_sock_card_ctl(4, (wc_term << 8) | clk_mode);
                } else if (s->x32_tx_len == 6 && s->x32_tx_buf[1] == 'C' &&
                           (s->x32_tx_buf[2] == '5' || s->x32_tx_buf[2] == '6') &&
                           (s->x32_tx_buf[3] >= '0' && s->x32_tx_buf[3] <= '9') &&
                           (s->x32_tx_buf[4] >= '0' && s->x32_tx_buf[4] <= '9') &&
                           (s->x32_tx_buf[5] == '-' || s->x32_tx_buf[5] == 'O' ||
                            s->x32_tx_buf[5] == 'C' || s->x32_tx_buf[5] == 'B')) {
                    uint32_t ch64 = (s->x32_tx_buf[2] == '6') ? 1u : 0u;
                    uint32_t tx_m = (uint32_t)(s->x32_tx_buf[3] - '0');
                    uint32_t rx_m = (uint32_t)(s->x32_tx_buf[4] - '0');
                    uint32_t src = (uint32_t)s->x32_tx_buf[5];
                    x32_dsp_sock_card_ctl(5, (ch64 << 24) | (tx_m << 16) | (rx_m << 8) | src);
                } else if (s->x32_tx_len == 5 && s->x32_tx_buf[1] == 'C' &&
                           (s->x32_tx_buf[2] == '8' || s->x32_tx_buf[2] == '4' || s->x32_tx_buf[2] == '6') &&
                           s->x32_tx_buf[3] >= '0' && s->x32_tx_buf[3] <= '5' &&
                           (s->x32_tx_buf[4] == 'C' || s->x32_tx_buf[4] == 'U')) {
                    uint32_t play_src = (s->x32_tx_buf[4] == 'U') ? 1u : 0u;
                    uint32_t rate_code = (s->x32_tx_buf[2] == '4') ? 1u :
                                         (s->x32_tx_buf[2] == '6') ? 2u : 0u;
                    uint32_t mode = (uint32_t)(s->x32_tx_buf[3] - '0');
                    x32_dsp_sock_card_ctl(6, (play_src << 16) | (rate_code << 8) | mode);
                } else {
                    x32_uart_push_str(s, "*8YY#");
                }
            } else if (s->x32_tx_len >= 1 && s->x32_tx_buf[0] == '9') {
                /* Board #9: X-LIVE / X-UREC / DN32-LIVE / DN32-UREC dual-SD recorder (*9A..*9Z#).
                 * Replies match dcpapp.elf jump table (0x8012f8c8): "00" = OK. */
                uint8_t op = (s->x32_tx_len >= 2) ? s->x32_tx_buf[1] : 0u;
                uint8_t arg = (s->x32_tx_len >= 3) ? s->x32_tx_buf[2] : 0u;
                const char *sd_env = getenv("X32_XLIVE_SD_SLOTS");
                unsigned sd_mask = (sd_env && sd_env[0]) ? (unsigned)atoi(sd_env) : 3u;
                x32_dsp_sock_card_ctl(7, ((uint32_t)op << 8) | (uint32_t)arg);
                {
                    char rbuf[64];
                    switch (op) {
                    case 'A':
                        if (arg == 'F') {
                            x32_uart_push_str(s, "*9AF0000000000000000#");
                        } else if (arg == 'N') {
                            x32_uart_push_str(s, "*9AN00000000#");
                        } else {
                            x32_uart_push_str(s, "*9A00#");
                        }
                        break;
                    case 'B':
                        /* *9B00<idx3><trk2><st1><len8><flg1><pos8># */
                        x32_uart_push_str(s, "*9B0000132000000000000000000#");
                        break;
                    case 'G': {
                        unsigned slot = (arg == '1') ? 1u : 0u;
                        unsigned present = (sd_mask >> slot) & 1u;
                        /* *9G<slot><0|1><8-hex free sectors># (~30 GiB FAT32 when inserted) */
                        snprintf(rbuf, sizeof(rbuf), "*9G%u%u%08X#",
                                 slot, present, present ? 0x03B00000u : 0u);
                        x32_uart_push_str(s, rbuf);
                        break;
                    }
                    case 'I':
                        x32_uart_push_str(s, "*9I0000000000#");
                        break;
                    case 'N':
                        snprintf(rbuf, sizeof(rbuf), "*9N%c0#",
                                 (arg >= '0' && arg <= '2') ? (char)arg : '0');
                        x32_uart_push_str(s, rbuf);
                        break;
                    default:
                        if (op >= 'A' && op <= 'Z') {
                            snprintf(rbuf, sizeof(rbuf), "*9%c00#", (char)op);
                            x32_uart_push_str(s, rbuf);
                        }
                        break;
                    }
                }
            }
            return;
        }
        if (s->x32_tx_len < sizeof(s->x32_tx_buf) - 1) {
            s->x32_tx_buf[s->x32_tx_len++] = ch;
        }
        return;
    }

    if (base == 0x50008000) {
        /* UART4: 5-pin MIDI DIN In/Out bridge (X32_MIDI_SOCK) */
        x32_surface_ensure_init(s);
        if (s->x32_surf_client_fd != X32_SURF_BAD_SOCK) {
            x32_surface_outq_push_byte(s, ch);
            x32_surface_outq_flush(s);
        }
        return;
    }

    if (base == 0x43f94000) {
        /* UART2: optional host socket mirror + surface MCU binary bus */
        x32_surface_ensure_init(s);

        if (ch == 0xfe) {
            s->x32_tx_esc = true;
            return;
        }
        if (s->x32_tx_esc) {
            s->x32_tx_esc = false;
            if (ch == 0xff) {
                if (s->x32_tx_in_frame &&
                    s->x32_tx_len < sizeof(s->x32_tx_buf)) {
                    s->x32_tx_buf[s->x32_tx_len++] = 0xfe;
                }
                return;
            }
            if (ch & 0x80) {
                /* Start of frame: ch = 0x80 | board_id */
                s->x32_tx_last_board = ch & 0x0f;
                s->x32_tx_in_frame = true;
                s->x32_tx_overflow = false;
                s->x32_tx_buf[0] = s->x32_tx_last_board;
                s->x32_tx_len = 1;
                return;
            }
            /* End of frame: ch is 7-bit checksum */
            if (s->x32_tx_in_frame && !s->x32_tx_overflow && s->x32_tx_len >= 3) {
                uint8_t board_id = s->x32_tx_buf[0];
                uint8_t cmd = s->x32_tx_buf[1];
                uint8_t subcmd = s->x32_tx_buf[2];
                const uint8_t *pl = &s->x32_tx_buf[3];
                uint32_t plen = s->x32_tx_len - 3;
                uint32_t acc = 0xfe - board_id - cmd - subcmd - plen;
                for (uint32_t i = 0; i < plen; i++) {
                    acc -= pl[i];
                }
                if ((acc & 0x7fu) == ch) {
                    x32_surface_cache_record(s, board_id, cmd, subcmd, pl, plen);
                    if (s->x32_surf_client_fd != X32_SURF_BAD_SOCK) {
                        x32_surface_outq_push_frame(s, board_id, cmd, subcmd, pl,
                                                    plen);
                        x32_surface_outq_flush(s);
                    }
                    if (cmd == 0x42 && subcmd == 0x00) {
                        /* Version query: match corefs binary/<name>_<rev>.bin
                         * Header at offset 0x28..0x2b is [major, minor, rev, 0x80|id];
                         * reply payload at [sp+0xe8..0xeb] is [0x80|id, rev, major, minor]. */
                        uint8_t reply[4] = { (uint8_t)(0x80 | board_id), 'A', 9, 1 };
                        if (board_id == 1) {
                            /* chedit_A.bin: off 0x28..0x2b = [8, 1, 'A', 0x81] */
                            reply[1] = 'A';
                            reply[2] = 8;
                            reply[3] = 1;
                        }
                        x32_uart2_send_frame(s, board_id, 0x42, 0x00, reply, 4);
                    }
                }
            }
            s->x32_tx_in_frame = false;
            s->x32_tx_overflow = false;
            s->x32_tx_len = 0;
            return;
        }
        if (!s->x32_tx_in_frame && s->x32_tx_last_board <= 0x0f) {
            /* Running-status continuation frame to same board_id (0x80142578) */
            s->x32_tx_in_frame = true;
            s->x32_tx_overflow = false;
            s->x32_tx_buf[0] = s->x32_tx_last_board;
            s->x32_tx_buf[1] = ch;
            s->x32_tx_len = 2;
        } else if (s->x32_tx_in_frame && !s->x32_tx_overflow) {
            if (s->x32_tx_len < sizeof(s->x32_tx_buf)) {
                s->x32_tx_buf[s->x32_tx_len++] = ch;
            } else {
                s->x32_tx_overflow = true;
            }
        }
    }
}
"""

replace("hw/char/imx_serial.c",
        "static void imx_serial_reset(IMXSerialState *s)\n{",
        HELPER_CODE + "\nstatic void imx_serial_reset(IMXSerialState *s)\n{")

replace("hw/char/imx_serial.c",
        """    fifo32_reset(&s->rx_fifo);
    timer_del(&s->ageing_timer);
}""",
        """    fifo32_reset(&s->rx_fifo);
    timer_del(&s->ageing_timer);
    s->x32_tx_len = 0;
    s->x32_tx_in_frame = false;
    s->x32_tx_esc = false;
    s->x32_tx_overflow = false;
    s->x32_tx_last_board = 0xff;
    s->x32_rx_len = 0;
    s->x32_rx_in_frame = false;
    s->x32_rx_esc = false;
    s->x32_rx_last_board = 0xff;
    s->x32_surf_inq_rd = 0;
    s->x32_surf_inq_wr = 0;
    if (s->x32_surf_client_fd == X32_SURF_BAD_SOCK) {
        s->x32_surf_outq_rd = 0;
        s->x32_surf_outq_wr = 0;
        s->x32_surf_want_write = false;
    }
    memset(s->x32_cache_fader_valid, 0, sizeof(s->x32_cache_fader_valid));
    memset(s->x32_cache_led_valid, 0, sizeof(s->x32_cache_led_valid));
    memset(s->x32_cache_ring_valid, 0, sizeof(s->x32_cache_ring_valid));
    memset(s->x32_cache_scrib_len, 0, sizeof(s->x32_cache_scrib_len));
    s->x32_cache_bright_valid = false;
    s->x32_cache_bright_board = 1;
    s->x32_cache_contrast_valid = false;
    s->x32_cache_contrast_board = 1;
    memset(s->x32_preamp_pad, 0, sizeof(s->x32_preamp_pad));
    memset(s->x32_preamp_range, 0, sizeof(s->x32_preamp_range));
    memset(s->x32_preamp_step, 0, sizeof(s->x32_preamp_step));
    memset(s->x32_preamp_48v, 0, sizeof(s->x32_preamp_48v));
    memset(s->x32_preamp_valid, 0, sizeof(s->x32_preamp_valid));
    if (s->iomem.addr == 0x43f94000 || s->iomem.addr == 0x50008000) {
        x32_surface_ensure_init(s);
    }
}""")

replace("hw/char/imx_serial.c",
        """    qemu_chr_fe_set_handlers(&s->chr, imx_can_receive, imx_receive,
                             imx_event, NULL, s, NULL, true);
}""",
        """    qemu_chr_fe_set_handlers(&s->chr, imx_can_receive, imx_receive,
                             imx_event, NULL, s, NULL, true);
    s->x32_surf_listen_fd = X32_SURF_BAD_SOCK;
    s->x32_surf_client_fd = X32_SURF_BAD_SOCK;
}""")

replace("hw/char/imx_serial.c",
        """            imx_update(s);
            imx_serial_rx_fifo_ageing_timer_restart(s);
            qemu_chr_fe_accept_input(&s->chr);
        }""",
        """            imx_update(s);
            imx_serial_rx_fifo_ageing_timer_restart(s);
            qemu_chr_fe_accept_input(&s->chr);
            if (s->x32_surf_client_fd != X32_SURF_BAD_SOCK &&
                (s->iomem.addr == 0x43f94000 || s->iomem.addr == 0x50008000)) {
                x32_surface_pump_rx(s);
            }
        }""")

replace("hw/char/imx_serial.c",
        """        if (value & UCR2_RXEN) {
            if (!(s->ucr2 & UCR2_RXEN)) {
                qemu_chr_fe_accept_input(&s->chr);
            }
        }
        s->ucr2 = value & 0xffff;""",
        """        if (value & UCR2_RXEN) {
            if (!(s->ucr2 & UCR2_RXEN)) {
                qemu_chr_fe_accept_input(&s->chr);
            }
        }
        s->ucr2 = value & 0xffff;
        if ((value & UCR2_RXEN) && s->x32_surf_client_fd != X32_SURF_BAD_SOCK &&
            s->iomem.addr == 0x43f94000) {
            x32_surface_pump_rx(s);
        }""")

replace("hw/char/imx_serial.c",
        """            s->usr1 |= USR1_TRDY;
            s->usr2 |= USR2_TXDC;
            imx_update(s);
        }
        break;""",
        """            s->usr1 |= USR1_TRDY;
            s->usr2 |= USR2_TXDC;
            imx_update(s);
            x32_uart_handle_tx(s, ch);
        }
        break;""")

print("X32 UART2/UART3 surface and expansion board responders patched")
