/*
 * X32 panel / i.MX25 LCDC model.
 *
 * The X32 GUI renders into a framebuffer in main memory: physical
 * 0x83F00000, indexed 8-bit pixels, 1024-byte line stride, 800x480.
 * The LCDC palette/register storage supplies the firmware-programmed colors.
 * This device models the LCDC registers from the i.MX25 reference manual
 * (chapter 33), drives a QEMU display console, and generates the real
 * BOF/EOF interrupts on AVIC source 39.
 *
 * Modelled:
 *   LSSAR/LVPWR/LSR   - background plane address, stride, size
 *   LIER/LISR/LICR    - interrupt enable/status (read-to-clear)/configuration
 *   graphic window    - LGWSAR/LGWSR/LGWVPWR/LGWPR/LGWCR (alpha blending)
 *   cursor registers  - LCPR/LCWHB/LCCMR (state only; no pixel plane yet)
 *   frame timing      - 60 Hz virtual-clock frames, BOF + EOF status/IRQ
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/units.h"
#include "exec/memory.h"
#include "exec/address-spaces.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "hw/sysbus.h"
#include "migration/vmstate.h"
#include "ui/console.h"
#include "qom/object.h"

#define TYPE_X32_PANEL "x32-panel"
OBJECT_DECLARE_SIMPLE_TYPE(X32PanelState, X32_PANEL)

/* i.MX25 LCDC register offsets (IMX25RM table 33-3). */
#define LSSAR    0x000
#define LSR      0x004
#define LVPWR    0x008
#define LCPR     0x00c
#define LCWHB    0x010
#define LCCMR    0x014
#define LPCR     0x018
#define LHCR     0x01c
#define LVCR     0x020
#define LPOR     0x024
#define LPCCR    0x02c
#define LDCR     0x030
#define LRMCR    0x034
#define LICR     0x038
#define LIER     0x03c
#define LISR     0x040
#define LGWSAR   0x050
#define LGWSR    0x054
#define LGWVPWR  0x058
#define LGWPOR   0x05c
#define LGWPR    0x060
#define LGWCR    0x064
#define LGWDCR   0x068
#define PALETTE    0x800   /* firmware's 256-entry B:G:R palette */
#define GW_PALETTE 0xc00   /* graphic window 256-entry mapping RAM */

/* LISR/LIER bits (IMX25RM table 33-23). */
#define LCDC_BOF      (1u << 0)
#define LCDC_EOF      (1u << 1)
#define LCDC_ERR_RES  (1u << 2)
#define LCDC_UDR_ERR  (1u << 3)
#define LCDC_GW_BOF   (1u << 4)
#define LCDC_GW_EOF   (1u << 5)
#define LCDC_GW_ERR   (1u << 6)
#define LCDC_GW_UDR   (1u << 7)
#define LCDC_FRAME_BITS (LCDC_BOF | LCDC_EOF | LCDC_GW_BOF | LCDC_GW_EOF)

#define X32_PANEL_FRAME_HZ 60

struct X32PanelState {
    SysBusDevice parent_obj;

    qemu_irq irq;
    QemuConsole *con;
    QEMUTimer *frame_timer;

    uint32_t fb_base;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint64_t frames;

    /* Graphic window (overlay plane). */
    uint32_t gw_base;
    uint32_t gw_width;
    uint32_t gw_height;
    uint32_t gw_stride;
    uint32_t gw_x;
    uint32_t gw_y;
    uint32_t gw_alpha;
    uint32_t gw_ck_rgb;
    bool gw_ck_enabled;
    bool gw_enabled;
    uint32_t frame_phase;       /* 0 = emit BOF, 1 = emit EOF */
    bool trace_enabled;
    bool force_full_update;
    DisplaySurface *last_surface;

    MemoryRegion lcdc;
    uint32_t regs[0x1000 / 4];
    uint32_t bg_pal_rgb[256];
    uint32_t gw_pal_rgb[256];
    uint8_t bg_buf[1024 * 600 * 4];
    uint8_t gw_buf[1024 * 600];
};

static uint32_t x32_cursor_color_rgb(uint32_t v)
{
    /* LCCMR packs R[17:12], G[11:6], B[5:0] (IMX25RM 33.3.7). */
    uint32_t r = (v >> 12) & 63u;
    uint32_t g = (v >> 6) & 63u;
    uint32_t b = v & 63u;
    r = (r << 2) | (r >> 4);
    g = (g << 2) | (g >> 4);
    b = (b << 2) | (b >> 4);
    return (r << 16) | (g << 8) | b;
}

static uint32_t x32_panel_palette_rgb(uint32_t v)
{
    /* Firmware's palette writer packs B:G:R as three 6-bit components. */
    uint32_t r = v & 63;
    uint32_t g = (v >> 6) & 63;
    uint32_t b = (v >> 12) & 63;
    r = (r << 2) | (r >> 4);
    g = (g << 2) | (g >> 4);
    b = (b << 2) | (b >> 4);
    return (r << 16) | (g << 8) | b;
}

static bool x32_panel_irq_level(X32PanelState *s)
{
    return (s->regs[LIER / 4] & s->regs[LISR / 4]) != 0;
}

static void x32_panel_update_irq(X32PanelState *s)
{
    qemu_set_irq(s->irq, x32_panel_irq_level(s));
}

static void x32_panel_set_status(X32PanelState *s, uint32_t bits)
{
    s->regs[LISR / 4] |= bits;
    x32_panel_update_irq(s);
}

static uint64_t x32_panel_read(void *opaque, hwaddr offset, unsigned size)
{
    X32PanelState *s = opaque;
    uint32_t val = s->regs[offset / 4];

    if (offset == LISR) {
        /* LISR is read-only and read-to-clear (IMX25RM 33.3.20). */
        s->regs[LISR / 4] = 0;
        x32_panel_update_irq(s);
    }
    if (s->trace_enabled && offset < PALETTE) {
        qemu_log_mask(LOG_GUEST_ERROR, "X32LCDC R %04x = %08x\n",
                      (unsigned)offset, val);
    }
    return val;
}

static void x32_panel_write(void *opaque, hwaddr offset, uint64_t value,
                            unsigned size)
{
    X32PanelState *s = opaque;
    uint32_t v = (uint32_t)value;

    if (s->trace_enabled && (offset < PALETTE ||
        (offset >= LGWSAR && offset <= LGWDCR))) {
        qemu_log_mask(LOG_GUEST_ERROR, "X32LCDC W %04x = %08x\n",
                      (unsigned)offset, v);
    }

    switch (offset) {
    case LSSAR:
        if (v) {
            s->fb_base = v & ~3u;
        }
        break;
    case LSR: {
        /* XMAX[25:16], YMAX[9:0]; ignore the partial values the X32
         * firmware leaves in these fields (its geometry comes from the
         * display driver struct, not the LCDC size register). */
        uint32_t xmax = (v >> 16) & 0x3ff;
        uint32_t ymax = v & 0x3ff;
        if (xmax >= 64 && xmax <= 1024 && ymax >= 64 && ymax < 600) {
            s->width = xmax;
            s->height = ymax + 1;
            s->force_full_update = true;
            qemu_console_resize(s->con, s->width, s->height);
        }
        break;
    }
    case LVPWR:
        if (v) {
            s->stride = (v & 0x3ff) * 4;
        }
        break;
    case LPCCR:
        /* LCDC contrast control PWM (IMX25RM 33.3.12); stored in regs[]. */
        s->regs[LPCCR / 4] = v;
        break;
    case LGWSAR:
        s->gw_base = v & ~3u;
        break;
    case LGWSR:
        s->gw_width = (v >> 16) & 0x3ff;
        s->gw_height = (v & 0x3ff) + 1;
        break;
    case LGWVPWR:
        s->gw_stride = (v & 0x3ff) * 4;
        break;
    case LGWPR:
        s->gw_x = (v >> 16) & 0x3ff;
        s->gw_y = v & 0x3ff;
        break;
    case LGWCR:
        s->gw_enabled = !!(v & (1u << 22));      /* GWE */
        s->gw_ck_enabled = !!(v & (1u << 23));   /* GWCKEN */
        s->gw_alpha = v >> 24;                    /* GWAV */
        s->gw_ck_rgb = ((v >> 12) & 63u) |
                       (((v >> 6) & 63u) << 6) |
                       ((v & 63u) << 12);
        if (!s->gw_enabled) {
            s->regs[LISR / 4] &= ~(LCDC_GW_BOF | LCDC_GW_EOF);
        }
        x32_panel_update_irq(s);
        break;
    case LCPR:
    case LCWHB:
    case LCCMR:
    case LPCR:
        s->force_full_update = true;
        break;
    case LIER:
        x32_panel_update_irq(s);
        break;
    case LISR:
        /* Read-only: writes have no effect. */
        return;
    default:
        break;
    }
    s->regs[offset / 4] = v;
    if (offset >= PALETTE && offset < GW_PALETTE) {
        uint32_t idx = (uint32_t)((offset - PALETTE) / 4);
        if (idx < 256) {
            s->bg_pal_rgb[idx] = x32_panel_palette_rgb(v);
            s->force_full_update = true;
        }
    } else if (offset >= GW_PALETTE && offset < 0x1000) {
        uint32_t idx = (uint32_t)((offset - GW_PALETTE) / 4);
        if (idx < 256) {
            s->gw_pal_rgb[idx] = x32_panel_palette_rgb(v);
            s->force_full_update = true;
        }
    }
}

static const MemoryRegionOps x32_panel_mmio_ops = {
    .read = x32_panel_read,
    .write = x32_panel_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

/* Alpha-blend the graphic window over the background plane, honouring the
 * window position and color-key register (GWCKR/G/C/B in LGWCR). */
static inline uint32_t x32_panel_blend(X32PanelState *s, uint32_t bg, uint32_t fg)
{
    uint32_t alpha = s->gw_alpha;
    uint32_t r, g, b;

    if (alpha == 0) {
        return bg;
    }
    if (alpha == 0xff) {
        return fg;
    }
    r = (((fg >> 16) & 0xff) * alpha + ((bg >> 16) & 0xff) * (255 - alpha)) / 255;
    g = (((fg >> 8) & 0xff) * alpha + ((bg >> 8) & 0xff) * (255 - alpha)) / 255;
    b = ((fg & 0xff) * alpha + (bg & 0xff) * (255 - alpha)) / 255;
    return (r << 16) | (g << 8) | b;
}

static void x32_panel_refresh(X32PanelState *s)
{
    DisplaySurface *surface = qemu_console_surface(s->con);
    uint32_t y;

    if (!surface || !surface_data(surface) ||
        s->width == 0 || s->height == 0 ||
        s->width > 1024 || s->height > 600) {
        return;
    }

    int bpp = surface_bits_per_pixel(surface);
    if (bpp != 16 && bpp != 32) {
        return;
    }

    bool force = s->force_full_update || (surface != s->last_surface);
    s->last_surface = surface;
    s->force_full_update = false;

    const uint32_t w = s->width;
    const uint32_t h = s->height;
    const uint32_t bpix = (s->regs[LPCR / 4] >> 25) & 7u;
    const uint32_t src_bpp_bytes = (bpix == 5u) ? 2u : ((bpix == 6u || bpix == 7u) ? 4u : 1u);
    const uint32_t min_stride = w * src_bpp_bytes;
    const bool bulk_bg = (s->stride >= min_stride && s->stride <= 4096u &&
                          (size_t)h * s->stride <= sizeof(s->bg_buf));
    const uint32_t bg_row_stride = bulk_bg ? s->stride : (1024u * src_bpp_bytes);
    if (bulk_bg) {
        address_space_read(&address_space_memory, s->fb_base,
                           MEMTXATTRS_UNSPECIFIED, s->bg_buf,
                           (size_t)h * s->stride);
    } else {
        for (y = 0; y < h; y++) {
            address_space_read(&address_space_memory,
                               s->fb_base + (uint64_t)y * s->stride,
                               MEMTXATTRS_UNSPECIFIED,
                               s->bg_buf + (size_t)y * bg_row_stride, min_stride);
        }
    }

    const bool gw_on = s->gw_enabled && s->gw_base && s->gw_stride &&
                       s->gw_width > 0 && s->gw_height > 0;
    const uint32_t gw_w = gw_on ? MIN(s->gw_width, 1024u) : 0;
    const uint32_t gw_y0 = s->gw_y;
    const uint32_t gw_y1 = gw_on ? MIN(h, s->gw_y + s->gw_height) : 0;
    const bool bulk_gw = gw_on && gw_y1 > gw_y0 &&
                         s->gw_stride >= gw_w && s->gw_stride <= 1024 &&
                         (size_t)(gw_y1 - gw_y0) * s->gw_stride <= sizeof(s->gw_buf);
    const uint32_t gw_row_stride = bulk_gw ? s->gw_stride : 1024;
    if (gw_on && gw_y1 > gw_y0) {
        if (bulk_gw) {
            address_space_read(&address_space_memory, s->gw_base,
                               MEMTXATTRS_UNSPECIFIED, s->gw_buf,
                               (size_t)(gw_y1 - gw_y0) * s->gw_stride);
        } else {
            for (y = gw_y0; y < gw_y1; y++) {
                address_space_read(&address_space_memory,
                                   s->gw_base + (uint64_t)(y - gw_y0) * s->gw_stride,
                                   MEMTXATTRS_UNSPECIFIED,
                                   s->gw_buf + (size_t)(y - gw_y0) * 1024, gw_w);
            }
        }
    }

    const size_t row_bytes = (size_t)w * (bpp == 32 ? 4u : 2u);
    int dirty_y0 = (int)h;
    int dirty_y1 = -1;
    uint32_t row32[1024];
    uint16_t row16[1024];
    const bool ck_en = s->gw_ck_enabled;
    const uint32_t ck_rgb = s->gw_ck_rgb;
    const uint32_t gw_x0 = s->gw_x;
    const uint32_t gw_x1 = MIN(w, s->gw_x + gw_w);

    /* Hardware cursor plane (LCPR / LCWHB / LCCMR, IMX25RM 33.3.5-7). */
    const uint32_t lcpr = s->regs[LCPR / 4];
    const uint32_t lcwhb = s->regs[LCWHB / 4];
    const uint32_t cur_cc = (lcpr >> 30) & 3u;
    const uint32_t cur_x0 = (lcpr >> 16) & 0x3ffu;
    const uint32_t cur_y0 = lcpr & 0x3ffu;
    const uint32_t cur_w = (lcwhb >> 24) & 0x1fu;
    const uint32_t cur_h = (lcwhb >> 16) & 0x1fu;
    const uint32_t cur_bd = lcwhb & 0xffu;
    const bool cur_blink_on = !((lcwhb & (1u << 31)) && cur_bd > 0 &&
                                ((s->frames / cur_bd) & 1u));
    const bool cur_on = (cur_cc != 0) && cur_w > 0 && cur_h > 0 && cur_blink_on;
    const uint32_t cur_x1 = MIN(w, cur_x0 + cur_w);
    const uint32_t cur_y1 = MIN(h, cur_y0 + cur_h);
    const uint32_t cur_rgb = x32_cursor_color_rgb(s->regs[LCCMR / 4]);

    for (y = 0; y < h; y++) {
        uint8_t *dst = (uint8_t *)surface_data(surface) + y * surface_stride(surface);
        const uint8_t *line = s->bg_buf + (size_t)y * bg_row_stride;
        const bool in_gw = gw_on && y >= gw_y0 && y < gw_y1 && gw_x1 > gw_x0;
        const uint8_t *gwline = in_gw
            ? (s->gw_buf + (size_t)(y - gw_y0) * gw_row_stride)
            : NULL;
        const bool in_cur = cur_on && y >= cur_y0 && y < cur_y1 && cur_x1 > cur_x0;

        if (bpp == 32) {
            if (bpix == 5u) {
                for (uint32_t x = 0; x < w; x++) {
                    uint16_t p = lduw_le_p(line + x * 2u);
                    uint32_t r = ((p >> 11) & 0x1fu); r = (r << 3) | (r >> 2);
                    uint32_t g = ((p >> 5) & 0x3fu);  g = (g << 2) | (g >> 4);
                    uint32_t b = (p & 0x1fu);         b = (b << 3) | (b >> 2);
                    row32[x] = 0xff000000u | (r << 16) | (g << 8) | b;
                }
            } else if (bpix == 6u || bpix == 7u) {
                for (uint32_t x = 0; x < w; x++) {
                    row32[x] = 0xff000000u | (ldl_le_p(line + x * 4u) & 0xffffffu);
                }
            } else {
                for (uint32_t x = 0; x < w; x++) {
                    row32[x] = 0xff000000u | s->bg_pal_rgb[line[x]];
                }
            }
            if (in_gw) {
                for (uint32_t x = gw_x0; x < gw_x1; x++) {
                    uint8_t gi = gwline[x - gw_x0];
                    if (!ck_en || ((s->regs[GW_PALETTE / 4 + gi] & 0x3ffffu) != ck_rgb)) {
                        row32[x] = 0xff000000u |
                            x32_panel_blend(s, row32[x] & 0xffffffu, s->gw_pal_rgb[gi]);
                    }
                }
            }
            if (in_cur) {
                for (uint32_t x = cur_x0; x < cur_x1; x++) {
                    uint32_t bg = row32[x] & 0xffffffu;
                    uint32_t px = (cur_cc == 1u) ? cur_rgb
                                : (cur_cc == 2u) ? (~bg & 0xffffffu)
                                : ((bg ^ cur_rgb) & 0xffffffu);
                    row32[x] = 0xff000000u | px;
                }
            }
            if (force || memcmp(dst, row32, row_bytes) != 0) {
                memcpy(dst, row32, row_bytes);
                if ((int)y < dirty_y0) {
                    dirty_y0 = (int)y;
                }
                dirty_y1 = (int)y;
            }
        } else {
            uint32_t bg_rgb_row[1024];
            if (bpix == 5u) {
                for (uint32_t x = 0; x < w; x++) {
                    uint16_t p = lduw_le_p(line + x * 2u);
                    uint32_t r = ((p >> 11) & 0x1fu); r = (r << 3) | (r >> 2);
                    uint32_t g = ((p >> 5) & 0x3fu);  g = (g << 2) | (g >> 4);
                    uint32_t b = (p & 0x1fu);         b = (b << 3) | (b >> 2);
                    bg_rgb_row[x] = (r << 16) | (g << 8) | b;
                    row16[x] = p;
                }
            } else if (bpix == 6u || bpix == 7u) {
                for (uint32_t x = 0; x < w; x++) {
                    uint32_t rgb = ldl_le_p(line + x * 4u) & 0xffffffu;
                    bg_rgb_row[x] = rgb;
                    row16[x] = ((rgb >> 8) & 0xf800) |
                               ((rgb >> 5) & 0x07e0) |
                               ((rgb >> 3) & 0x001f);
                }
            } else {
                for (uint32_t x = 0; x < w; x++) {
                    uint32_t rgb = s->bg_pal_rgb[line[x]];
                    bg_rgb_row[x] = rgb;
                    row16[x] = ((rgb >> 8) & 0xf800) |
                               ((rgb >> 5) & 0x07e0) |
                               ((rgb >> 3) & 0x001f);
                }
            }
            if (in_gw) {
                for (uint32_t x = gw_x0; x < gw_x1; x++) {
                    uint8_t gi = gwline[x - gw_x0];
                    if (!ck_en || ((s->regs[GW_PALETTE / 4 + gi] & 0x3ffffu) != ck_rgb)) {
                        uint32_t rgb = x32_panel_blend(s, bg_rgb_row[x],
                                                       s->gw_pal_rgb[gi]);
                        bg_rgb_row[x] = rgb;
                        row16[x] = ((rgb >> 8) & 0xf800) |
                                   ((rgb >> 5) & 0x07e0) |
                                   ((rgb >> 3) & 0x001f);
                    }
                }
            }
            if (in_cur) {
                for (uint32_t x = cur_x0; x < cur_x1; x++) {
                    uint32_t bg = bg_rgb_row[x];
                    uint32_t rgb = (cur_cc == 1u) ? cur_rgb
                                 : (cur_cc == 2u) ? (~bg & 0xffffffu)
                                 : ((bg ^ cur_rgb) & 0xffffffu);
                    row16[x] = ((rgb >> 8) & 0xf800) |
                               ((rgb >> 5) & 0x07e0) |
                               ((rgb >> 3) & 0x001f);
                }
            }
            if (force || memcmp(dst, row16, row_bytes) != 0) {
                memcpy(dst, row16, row_bytes);
                if ((int)y < dirty_y0) {
                    dirty_y0 = (int)y;
                }
                dirty_y1 = (int)y;
            }
        }
    }

    if (dirty_y0 <= dirty_y1) {
        dpy_gfx_update(s->con, 0, dirty_y0, w, dirty_y1 - dirty_y0 + 1);
    }
}

/* Split BOF/EOF frame timing (exact 60.00 Hz = 16,666,667 ns period):
 * phase 0 asserts BOF (+GW_BOF), phase 1 asserts EOF (+GW_EOF) 1 ms later.
 * IRQ stays asserted until LISR is read. */
static void x32_panel_frame(void *opaque)
{
    X32PanelState *s = X32_PANEL(opaque);
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint32_t bits;

    if (s->frame_phase == 0) {
        bits = LCDC_BOF | (s->gw_enabled ? LCDC_GW_BOF : 0u);
        s->frame_phase = 1;
        x32_panel_set_status(s, bits);
        timer_mod(s->frame_timer, now + 1000000LL);
    } else {
        s->frames++;
        bits = LCDC_EOF | (s->gw_enabled ? LCDC_GW_EOF : 0u);
        s->frame_phase = 0;
        x32_panel_set_status(s, bits);
        timer_mod(s->frame_timer, now + 15666667LL);
    }

    if (s->trace_enabled) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "X32LCDC frame %" PRIu64 " phase=%u LISR=%08x LIER=%08x irq=%d\n",
                      s->frames, s->frame_phase, s->regs[LISR / 4], s->regs[LIER / 4],
                      x32_panel_irq_level(s));
    }
}

static void x32_panel_update(void *opaque)
{
    x32_panel_refresh(X32_PANEL(opaque));
}

static void x32_panel_invalidate(void *opaque)
{
    X32PanelState *s = X32_PANEL(opaque);
    s->force_full_update = true;
}

static const GraphicHwOps x32_panel_ops = {
    .invalidate = x32_panel_invalidate,
    .gfx_update = x32_panel_update,
};

static void x32_panel_realize(DeviceState *dev, Error **errp)
{
    X32PanelState *s = X32_PANEL(dev);

    s->trace_enabled = getenv("X32_LCDC_TRACE") != NULL;
    s->force_full_update = true;

    sysbus_init_irq(SYS_BUS_DEVICE(dev), &s->irq);

    memory_region_init_io(&s->lcdc, OBJECT(s), &x32_panel_mmio_ops, s,
                          "x32-lcdc", 0x1000);
    /* The board already maps the real LCDC here; mirror its registers. */
    memory_region_add_subregion_overlap(get_system_memory(), 0x53fbc000,
                                        &s->lcdc, 1);

    s->con = graphic_console_init(dev, 0, &x32_panel_ops, s);
    qemu_console_resize(s->con, s->width, s->height);

    s->frame_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, x32_panel_frame, s);
    timer_mod(s->frame_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 16666667LL);
}

static const Property x32_panel_properties[] = {
    DEFINE_PROP_UINT32("fb-base", X32PanelState, fb_base, 0x83f00000),
    DEFINE_PROP_UINT32("width", X32PanelState, width, 800),
    DEFINE_PROP_UINT32("height", X32PanelState, height, 480),
    DEFINE_PROP_UINT32("stride", X32PanelState, stride, 1024),
};

static const VMStateDescription vmstate_x32_panel = {
    .name = TYPE_X32_PANEL,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(fb_base, X32PanelState),
        VMSTATE_UINT32(width, X32PanelState),
        VMSTATE_UINT32(height, X32PanelState),
        VMSTATE_UINT32(stride, X32PanelState),
        VMSTATE_UINT64(frames, X32PanelState),
        VMSTATE_UINT32(gw_base, X32PanelState),
        VMSTATE_UINT32(gw_width, X32PanelState),
        VMSTATE_UINT32(gw_height, X32PanelState),
        VMSTATE_UINT32(gw_stride, X32PanelState),
        VMSTATE_UINT32(gw_x, X32PanelState),
        VMSTATE_UINT32(gw_y, X32PanelState),
        VMSTATE_UINT32(gw_alpha, X32PanelState),
        VMSTATE_UINT32(gw_ck_rgb, X32PanelState),
        VMSTATE_BOOL(gw_ck_enabled, X32PanelState),
        VMSTATE_BOOL(gw_enabled, X32PanelState),
        VMSTATE_UINT32(frame_phase, X32PanelState),
        VMSTATE_UINT32_ARRAY(regs, X32PanelState, 0x1000 / 4),
        VMSTATE_UINT32_ARRAY(bg_pal_rgb, X32PanelState, 256),
        VMSTATE_UINT32_ARRAY(gw_pal_rgb, X32PanelState, 256),
        VMSTATE_TIMER_PTR(frame_timer, X32PanelState),
        VMSTATE_END_OF_LIST()
    }
};

static void x32_panel_reset(DeviceState *dev)
{
    X32PanelState *s = X32_PANEL(dev);
    memset(s->regs, 0, sizeof(s->regs));
    memset(s->bg_pal_rgb, 0, sizeof(s->bg_pal_rgb));
    memset(s->gw_pal_rgb, 0, sizeof(s->gw_pal_rgb));
    s->gw_base = 0;
    s->gw_width = 0;
    s->gw_height = 0;
    s->gw_stride = 0;
    s->gw_x = 0;
    s->gw_y = 0;
    s->gw_alpha = 0;
    s->gw_ck_rgb = 0;
    s->gw_ck_enabled = false;
    s->gw_enabled = false;
    s->frame_phase = 0;
    s->frames = 0;
    s->last_surface = NULL;
    s->force_full_update = true;
    if (s->frame_timer) {
        timer_mod(s->frame_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000000LL);
    }
    qemu_set_irq(s->irq, 0);
}

static void x32_panel_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = x32_panel_realize;
    dc->vmsd = &vmstate_x32_panel;
    device_class_set_legacy_reset(dc, x32_panel_reset);
    device_class_set_props(dc, x32_panel_properties);
    dc->desc = "X32 i.MX25 LCDC / panel model";
}

static const TypeInfo x32_panel_types[] = {
    {
        .name          = TYPE_X32_PANEL,
        .parent        = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(X32PanelState),
        .class_init    = x32_panel_class_init,
    },
};

DEFINE_TYPES(x32_panel_types)
