/*
 * SHARC (ADSP-2137x) SPI slave and live dual-SHARC co-simulation client
 * for the X32 DSP bus (CSPI1).
 *
 * Boot handshake and runtime FIQ frames are described in x32_dsp.h.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "migration/vmstate.h"
#include "hw/ssi/x32_dsp.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET x32_sock_t;
#define X32_INVALID_SOCK INVALID_SOCKET
#define x32_sock_close(fd) closesocket(fd)
#else
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
typedef int x32_sock_t;
#define X32_INVALID_SOCK (-1)
#define x32_sock_close(fd) close(fd)
#endif

/* Optional table of real SHARC replies captured by
 * `x32emu dsp-replay ... --dump-replies`. */
#define REPLY_HASH_BITS 16
#define REPLY_HASH_SIZE (1u << REPLY_HASH_BITS)
typedef struct {
    uint32_t key;
    uint32_t val;
    bool used;
} DspReply;
static DspReply reply_table[REPLY_HASH_SIZE];
static bool reply_table_loaded;

static void x32_dsp_load_replies(void)
{
    const char *path = getenv("X32_DSP_REPLY_FILE");
    FILE *f;
    unsigned key, val;
    if (!path || reply_table_loaded) {
        return;
    }
    f = fopen(path, "r");
    if (!f) {
        return;
    }
    while (fscanf(f, "%x %x", &key, &val) == 2) {
        unsigned slot = (key * 2654435761u) >> (32 - REPLY_HASH_BITS);
        unsigned probes = 0;
        while (reply_table[slot].used && reply_table[slot].key != key) {
            if (++probes >= REPLY_HASH_SIZE) {
                break;
            }
            slot = (slot + 1) & (REPLY_HASH_SIZE - 1);
        }
        if (probes >= REPLY_HASH_SIZE) {
            break;
        }
        reply_table[slot].used = true;
        reply_table[slot].key = key;
        reply_table[slot].val = val;
    }
    fclose(f);
    reply_table_loaded = true;
}

static bool x32_dsp_lookup(uint32_t word, uint32_t *out)
{
    unsigned slot = (word * 2654435761u) >> (32 - REPLY_HASH_BITS);
    unsigned probes = 0;
    while (reply_table[slot].used && probes < REPLY_HASH_SIZE) {
        if (reply_table[slot].key == word) {
            if (out) {
                *out = reply_table[slot].val;
            }
            return true;
        }
        slot = (slot + 1) & (REPLY_HASH_SIZE - 1);
        probes++;
    }
    return false;
}

#define DSP_HS_MAGIC 0xFEDCBA98u
#define DSP_HS_REPLY 0x0000073Eu
#define DSP_LOG_WORDS 40000
#define DSP_HANDSHAKE_ADDR 0x9800cu

static inline bool x32_dsp_debug_enabled(void)
{
    static int v = -1;
    if (v < 0) {
        v = (getenv("X32_DSP_DEBUG") != NULL) ? 1 : 0;
    }
    return v != 0;
}

static inline bool x32_dsp_logtraffic_enabled(void)
{
    static int v = -1;
    if (v < 0) {
        v = (getenv("X32_DSP_LOGTRAFFIC") != NULL) ? 1 : 0;
    }
    return v != 0;
}

static uint32_t x32_dsp_reply_word(void)
{
    static int inited = 0;
    static uint32_t val = 0;
    if (!inited) {
        const char *v = getenv("X32_DSP_REPLY_HEX");
        val = v ? (uint32_t)strtoul(v, NULL, 16) : 0;
        inited = 1;
    }
    return val;
}

static uint32_t x32_dsp_reply_for_addr(uint32_t addr)
{
    if (reply_table_loaded) {
        uint32_t v = 0;
        if (x32_dsp_lookup(addr, &v)) {
            return v;
        }
    }
    return x32_dsp_reply_word();
}

static uint8_t g_active_cs;

void x32_dsp_select_cs(uint8_t cs)
{
    g_active_cs = cs & 1u;
}

static void x32_dsp_frame_word(X32DspChState *s, uint32_t word)
{
    if (word == DSP_HS_MAGIC && s->frame_state != 3) {
        s->frame_state = 1;
        return;
    }
    if (s->frame_state == 1) {
        s->frame_addr = word & 0xfffff;
        s->frame_read = !(word & (1u << 30));
        s->frame_state = 2;
    } else if (s->frame_state == 2) {
        s->frame_count = word;
        s->frame_idx = 0;
        if (word == 0 && !s->frame_read) {
            s->frame_state = 0;
        } else {
            s->frame_state = 3;
            if (s->frame_read) {
                s->resp = x32_dsp_reply_for_addr(s->frame_addr);
                if (x32_dsp_debug_enabled()) {
                    qemu_log_mask(LOG_GUEST_ERROR,
                                  "X32DSP read frame addr=%05x count=%d reply=%08x\n",
                                  s->frame_addr, (int)word, s->resp);
                }
            }
        }
    } else if (s->frame_state == 3) {
        if (s->frame_read && s->frame_idx < s->frame_count) {
            s->resp = x32_dsp_reply_for_addr(s->frame_addr + s->frame_idx + 1);
        }
        uint32_t limit = s->frame_read ? (s->frame_count + 1u) : s->frame_count;
        if (++s->frame_idx >= limit) {
            s->frame_state = 0;
        }
    }
}

static void x32_dsp_process_word(X32DspChState *s, uint8_t cs, uint32_t word)
{
    if (x32_dsp_logtraffic_enabled() && s->words < DSP_LOG_WORDS) {
        fprintf(stderr, "DSP%u word %u: %08x\n", cs, s->words, word);
    }
    if (s->booted) {
        s->rt_words++;
    }
    s->words++;

    if (word == DSP_HS_MAGIC && s->frame_state != 3) {
        s->handshake = true;
        s->hs_count = 0;
        s->resp = 0;
        s->booted = false;
        s->rt_words = 0;
        x32_dsp_frame_word(s, word);
        if (x32_dsp_debug_enabled()) {
            fprintf(stderr, "DSP%u handshake start\n", cs);
        }
        return;
    }

    if (!s->handshake) {
        x32_dsp_frame_word(s, word);
        return;
    }

    {
        static const uint32_t expect[5] = { 0x0009800cu, 0x00000002u, 0, 0, 0 };
        int idx = s->hs_count;

        if (idx >= 5 || word != expect[idx]) {
            s->handshake = false;
            s->resp = 0;
            s->frame_addr = word & 0xfffff;
            s->frame_read = !(word & (1u << 30));
            s->frame_state = (word == DSP_HANDSHAKE_ADDR) ? 0 : 2;
            return;
        }
    }

    s->hs_count++;
    if (s->hs_count == 4) {
        s->resp = DSP_HS_REPLY;
    } else {
        s->resp = 0;
    }
    if (s->hs_count >= 5) {
        s->handshake = false;
        s->booted = true;
        s->rt_words = 0;
        s->frame_state = 0;
        if (x32_dsp_debug_enabled()) {
            fprintf(stderr, "DSP%u handshake complete (%u words total)\n",
                    cs, s->words);
        }
    }
}

/* -------------------------------------------------------------------------
 * Live co-simulation socket client (`X32_DSP_SOCK=/path/to/dsp.sock` or `tcp:HOST:PORT`).
 */
typedef struct __attribute__((packed)) {
    uint64_t t_ns;
    uint32_t word;
    uint8_t cs;
    uint8_t flags;
    uint16_t pad;
} X32DspSockMsg;

#define X32_DSP_TX_BATCH 256

static struct {
    x32_sock_t fd;
    bool inited;
    bool enabled;
    bool force_sync;
    int64_t blocked_ns;
    X32DspSockMsg tx_buf[X32_DSP_TX_BATCH];
    size_t tx_cnt;
    uint8_t frame_state[4];
    uint32_t frame_rem[4];
    bool frame_read[4];
    bool hs_mode[4];
    bool booted[4];
} g_dsp_sock = { .fd = X32_INVALID_SOCK };

static bool sock_write_all(x32_sock_t fd, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    while (len > 0) {
#ifdef _WIN32
        int n = send(fd, (const char *)p, (int)len, 0);
        if (n < 0) {
            if (WSAGetLastError() == WSAEINTR) {
                continue;
            }
            return false;
        }
#elif defined(MSG_NOSIGNAL)
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
#else
        ssize_t n = send(fd, p, len, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
#endif
        if (n == 0) {
            return false;
        }
        p += (size_t)n;
        len -= (size_t)n;
    }
    return true;
}

static bool sock_read_all(x32_sock_t fd, void *buf, size_t len)
{
    uint8_t *p = (uint8_t *)buf;
    while (len > 0) {
#ifdef _WIN32
        int n = recv(fd, (char *)p, (int)len, 0);
        if (n < 0) {
            if (WSAGetLastError() == WSAEINTR) {
                continue;
            }
            return false;
        }
#else
        ssize_t n = recv(fd, p, len, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
#endif
        if (n == 0) {
            return false;
        }
        p += (size_t)n;
        len -= (size_t)n;
    }
    return true;
}

static x32_sock_t connect_tcp_endpoint(const char *host, const char *port)
{
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0 || !res) {
        return X32_INVALID_SOCK;
    }
    x32_sock_t fd = X32_INVALID_SOCK;
    for (struct addrinfo *rp = res; rp; rp = rp->ai_next) {
        fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd == X32_INVALID_SOCK) {
            continue;
        }
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
#ifdef SO_NOSIGPIPE
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
        if (connect(fd, rp->ai_addr, (int)rp->ai_addrlen) == 0) {
            break;
        }
        x32_sock_close(fd);
        fd = X32_INVALID_SOCK;
    }
    freeaddrinfo(res);
    return fd;
}

static void x32_dsp_sock_init(void)
{
    const char *path;

    if (g_dsp_sock.inited) {
        return;
    }
    g_dsp_sock.inited = true;
    path = getenv("X32_DSP_SOCK");
    if (!path || !path[0]) {
        return;
    }
#ifdef _WIN32
    {
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
    }
#endif
    g_dsp_sock.enabled = true;
    g_dsp_sock.force_sync = getenv("X32_DSP_SOCK_SYNC") != NULL;

    if (strncmp(path, "tcp:", 4) == 0 ||
        (strchr(path, ':') != NULL &&
         !(((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
           path[1] == ':' && (path[2] == '\\' || path[2] == '/')))) {
        const char *spec = (strncmp(path, "tcp:", 4) == 0) ? (path + 4) : path;
        const char *colon = strrchr(spec, ':');
        if (!colon || !colon[1]) {
            fprintf(stderr, "X32_DSP_SOCK invalid tcp endpoint: %s\n", path);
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
            host[hlen] = '\0';
        }
        const char *port = colon + 1;
        for (int attempt = 0; attempt < 100; attempt++) {
            x32_sock_t fd = connect_tcp_endpoint(host, port);
            if (fd != X32_INVALID_SOCK) {
                g_dsp_sock.fd = fd;
                return;
            }
            g_usleep(20000);
        }
        fprintf(stderr, "X32_DSP_SOCK failed to connect tcp %s:%s\n", host, port);
        return;
    }

#ifndef _WIN32
    {
        struct sockaddr_un sa;
        if (strlen(path) >= sizeof(sa.sun_path)) {
            fprintf(stderr, "X32_DSP_SOCK path too long: %s\n", path);
            return;
        }

        for (int attempt = 0; attempt < 100; attempt++) {
            x32_sock_t fd = socket(AF_UNIX, SOCK_STREAM, 0);
            if (fd == X32_INVALID_SOCK) {
                return;
            }
#ifdef SO_NOSIGPIPE
            int one = 1;
            setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
            memset(&sa, 0, sizeof(sa));
            sa.sun_family = AF_UNIX;
            strncpy(sa.sun_path, path, sizeof(sa.sun_path) - 1);
            if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0) {
                g_dsp_sock.fd = fd;
                return;
            }
            x32_sock_close(fd);
            g_usleep(20000);
        }
        fprintf(stderr, "X32_DSP_SOCK failed to connect to %s: %s\n",
                path, strerror(errno));
    }
#endif
}

bool x32_dsp_sock_enabled(void)
{
    x32_dsp_sock_init();
    return g_dsp_sock.fd != X32_INVALID_SOCK;
}

void x32_dsp_sock_fpga_route(uint32_t addr, uint32_t val)
{
    x32_dsp_sock_init();
    if (g_dsp_sock.fd == X32_INVALID_SOCK) {
        return;
    }
    if (g_dsp_sock.tx_cnt + 3 > X32_DSP_TX_BATCH) {
        if (!sock_write_all(g_dsp_sock.fd, g_dsp_sock.tx_buf,
                            g_dsp_sock.tx_cnt * sizeof(X32DspSockMsg))) {
            x32_sock_close(g_dsp_sock.fd);
            g_dsp_sock.fd = X32_INVALID_SOCK;
            g_dsp_sock.tx_cnt = 0;
            return;
        }
        g_dsp_sock.tx_cnt = 0;
    }
    int64_t t_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int64_t t_adj = (t_ns >= g_dsp_sock.blocked_ns) ? (t_ns - g_dsp_sock.blocked_ns) : 0;
    X32DspSockMsg *m = &g_dsp_sock.tx_buf[g_dsp_sock.tx_cnt++];
    m->t_ns = (uint64_t)t_adj;
    m->word = addr;
    m->cs = 2;
    m->flags = 0;
    m->pad = 0;      /* pad=0: route address */
    m = &g_dsp_sock.tx_buf[g_dsp_sock.tx_cnt++];
    m->t_ns = (uint64_t)t_adj;
    m->word = val;
    m->cs = 2;
    m->flags = 0;
    m->pad = 1;      /* pad=1: route value */
    /* Flush route writes promptly so dynamic matrix patching takes effect immediately. */
    if (!sock_write_all(g_dsp_sock.fd, g_dsp_sock.tx_buf,
                        g_dsp_sock.tx_cnt * sizeof(X32DspSockMsg))) {
        x32_sock_close(g_dsp_sock.fd);
        g_dsp_sock.fd = X32_INVALID_SOCK;
    }
    g_dsp_sock.tx_cnt = 0;
}

void x32_dsp_sock_card_ctl(uint16_t subcmd, uint32_t val)
{
    x32_dsp_sock_init();
    if (g_dsp_sock.fd == X32_INVALID_SOCK) {
        return;
    }
    if (g_dsp_sock.tx_cnt + 2 > X32_DSP_TX_BATCH) {
        if (!sock_write_all(g_dsp_sock.fd, g_dsp_sock.tx_buf,
                            g_dsp_sock.tx_cnt * sizeof(X32DspSockMsg))) {
            x32_sock_close(g_dsp_sock.fd);
            g_dsp_sock.fd = X32_INVALID_SOCK;
            g_dsp_sock.tx_cnt = 0;
            return;
        }
        g_dsp_sock.tx_cnt = 0;
    }
    int64_t t_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int64_t t_adj = (t_ns >= g_dsp_sock.blocked_ns) ? (t_ns - g_dsp_sock.blocked_ns) : 0;
    X32DspSockMsg *m = &g_dsp_sock.tx_buf[g_dsp_sock.tx_cnt++];
    m->t_ns = (uint64_t)t_adj;
    m->word = val;
    m->cs = 3;
    m->flags = 0;
    m->pad = subcmd;
    if (!sock_write_all(g_dsp_sock.fd, g_dsp_sock.tx_buf,
                        g_dsp_sock.tx_cnt * sizeof(X32DspSockMsg))) {
        x32_sock_close(g_dsp_sock.fd);
        g_dsp_sock.fd = X32_INVALID_SOCK;
    }
    g_dsp_sock.tx_cnt = 0;
}

uint32_t x32_dsp_sock_exchange(uint8_t cs, uint32_t tx_word, int64_t t_ns)
{
    bool need_sync = false;
    uint32_t rx = 0;

    x32_dsp_sock_init();
    if (g_dsp_sock.fd == X32_INVALID_SOCK) {
        return 0;
    }

    /* cs=2 is reserved for FPGA routes and cs=3 for card control packets. */
    cs &= 1u;
    if (tx_word == DSP_HS_MAGIC &&
        !(g_dsp_sock.frame_state[cs] == 3 && g_dsp_sock.frame_rem[cs] > 0)) {
        g_dsp_sock.frame_state[cs] = 1;
        g_dsp_sock.hs_mode[cs] = false;
        g_dsp_sock.frame_read[cs] = false;
        g_dsp_sock.frame_rem[cs] = 0;
        need_sync = false;
    } else if (g_dsp_sock.frame_state[cs] == 1) {
        if (tx_word == 0x0009800Cu) {
            g_dsp_sock.hs_mode[cs] = true;
        } else {
            g_dsp_sock.frame_read[cs] = !(tx_word & (1u << 30));
        }
        g_dsp_sock.frame_state[cs] = 2;
        need_sync = false;
    } else if (g_dsp_sock.frame_state[cs] == 2) {
        g_dsp_sock.frame_state[cs] = 3;
        g_dsp_sock.frame_rem[cs] =
            (g_dsp_sock.hs_mode[cs] || g_dsp_sock.frame_read[cs])
                ? (tx_word + 1u)
                : tx_word;
        if (g_dsp_sock.frame_rem[cs] == 0) {
            if (g_dsp_sock.hs_mode[cs]) {
                g_dsp_sock.booted[cs] = true;
            }
            g_dsp_sock.frame_state[cs] = 0;
            g_dsp_sock.hs_mode[cs] = false;
        }
        need_sync = false;
    } else if (g_dsp_sock.frame_state[cs] == 3) {
        need_sync = g_dsp_sock.hs_mode[cs] || g_dsp_sock.frame_read[cs];
        if (g_dsp_sock.frame_rem[cs] > 0 && --g_dsp_sock.frame_rem[cs] == 0) {
            if (g_dsp_sock.hs_mode[cs]) {
                g_dsp_sock.booted[cs] = true;
            }
            g_dsp_sock.frame_state[cs] = 0;
            g_dsp_sock.hs_mode[cs] = false;
        }
    } else {
        need_sync = g_dsp_sock.booted[cs];
    }

    if (g_dsp_sock.force_sync) {
        need_sync = true;
    }

    int64_t t_adj = (t_ns >= g_dsp_sock.blocked_ns) ? (t_ns - g_dsp_sock.blocked_ns) : 0;
    X32DspSockMsg *m = &g_dsp_sock.tx_buf[g_dsp_sock.tx_cnt++];
    m->t_ns = (uint64_t)t_adj;
    m->word = tx_word;
    m->cs = cs;
    m->flags = need_sync ? 1u : 0u;
    m->pad = 0;

    if (need_sync || g_dsp_sock.tx_cnt >= X32_DSP_TX_BATCH) {
        int64_t t_before = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        if (!sock_write_all(g_dsp_sock.fd, g_dsp_sock.tx_buf,
                            g_dsp_sock.tx_cnt * sizeof(X32DspSockMsg))) {
            x32_sock_close(g_dsp_sock.fd);
            g_dsp_sock.fd = X32_INVALID_SOCK;
            g_dsp_sock.tx_cnt = 0;
            return 0;
        }
        g_dsp_sock.tx_cnt = 0;
        if (need_sync) {
            if (!sock_read_all(g_dsp_sock.fd, &rx, sizeof(rx))) {
                x32_sock_close(g_dsp_sock.fd);
                g_dsp_sock.fd = X32_INVALID_SOCK;
                return 0;
            }
        }
        int64_t t_after = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        if (t_after > t_before) {
            g_dsp_sock.blocked_ns += (t_after - t_before);
        }
    }
    return rx;
}

static uint32_t x32_dsp_transfer(SSIPeripheral *dev, uint32_t value)
{
    X32DspState *s = X32_DSP(dev);
    uint8_t cs = g_active_cs & 1u;
    X32DspChState *c = &s->ch[cs];
    uint8_t in = value & 0xff;
    uint8_t out = (c->resp >> (24 - 8 * c->byte_idx)) & 0xff;

    s->active_cs = cs;
    c->cur_word = (c->cur_word << 8) | in;
    c->byte_idx++;
    if (c->byte_idx == 4) {
        c->byte_idx = 0;
        x32_dsp_process_word(c, cs, c->cur_word);
        if (reply_table_loaded && !c->handshake && c->booted && c->frame_state == 0) {
            uint32_t lv = 0;
            if (x32_dsp_lookup(c->cur_word, &lv)) {
                c->resp = lv;
            }
        }
        c->cur_word = 0;
    }

    return out;
}

static int x32_dsp_cs_polarity(SSIPeripheral *dev, bool level)
{
    return 1; /* active low */
}

static void x32_dsp_reset(DeviceState *dev)
{
    X32DspState *s = X32_DSP(dev);

    s->active_cs = 0;
    g_active_cs = 0;
    memset(s->ch, 0, sizeof(s->ch));
    memset(g_dsp_sock.frame_state, 0, sizeof(g_dsp_sock.frame_state));
    memset(g_dsp_sock.frame_rem, 0, sizeof(g_dsp_sock.frame_rem));
    memset(g_dsp_sock.frame_read, 0, sizeof(g_dsp_sock.frame_read));
    memset(g_dsp_sock.hs_mode, 0, sizeof(g_dsp_sock.hs_mode));
    memset(g_dsp_sock.booted, 0, sizeof(g_dsp_sock.booted));
}

static void x32_dsp_realize(SSIPeripheral *dev, Error **errp)
{
    X32DspState *s = X32_DSP(dev);

    s->active_cs = 0;
    memset(s->ch, 0, sizeof(s->ch));
    x32_dsp_load_replies();
}

static const VMStateDescription vmstate_x32_dsp_ch = {
    .name = "x32-dsp-ch",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(cur_word, X32DspChState),
        VMSTATE_INT32(byte_idx, X32DspChState),
        VMSTATE_UINT32(resp, X32DspChState),
        VMSTATE_BOOL(handshake, X32DspChState),
        VMSTATE_INT32(hs_count, X32DspChState),
        VMSTATE_UINT32(words, X32DspChState),
        VMSTATE_BOOL(booted, X32DspChState),
        VMSTATE_UINT32(rt_words, X32DspChState),
        VMSTATE_UINT32(frame_state, X32DspChState),
        VMSTATE_BOOL(frame_read, X32DspChState),
        VMSTATE_UINT32(frame_addr, X32DspChState),
        VMSTATE_UINT32(frame_count, X32DspChState),
        VMSTATE_UINT32(frame_idx, X32DspChState),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_x32_dsp = {
    .name = "x32-dsp",
    .version_id = 2,
    .minimum_version_id = 2,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(active_cs, X32DspState),
        VMSTATE_STRUCT_ARRAY(ch, X32DspState, 2, 1, vmstate_x32_dsp_ch, X32DspChState),
        VMSTATE_END_OF_LIST()
    }
};

static void x32_dsp_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    SSIPeripheralClass *k = SSI_PERIPHERAL_CLASS(klass);

    k->realize = x32_dsp_realize;
    k->transfer = x32_dsp_transfer;
    k->set_cs = x32_dsp_cs_polarity;
    k->cs_polarity = SSI_CS_LOW;
    device_class_set_legacy_reset(dc, x32_dsp_reset);
    dc->vmsd = &vmstate_x32_dsp;
}

static const TypeInfo x32_dsp_types[] = {
    {
        .name          = TYPE_X32_DSP,
        .parent        = TYPE_SSI_PERIPHERAL,
        .instance_size = sizeof(X32DspState),
        .class_init    = x32_dsp_class_init,
    },
};

DEFINE_TYPES(x32_dsp_types)
