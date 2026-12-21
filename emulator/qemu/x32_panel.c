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
    bool trace_enabled;
    bool force_full_update;
    DisplaySurface *last_surface;

    MemoryRegion lcdc;
    uint32_t regs[0x1000 / 4];
    uint32_t bg_pal_rgb[256];
    uint32_t gw_pal_rgb[256];
    uint8_t bg_buf[1024 * 600];
    uint8_t gw_buf[1024 * 600];
};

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
        if (xmax >= 64 && xmax <= 1024 && ymax >= 64 && ymax <= 600) {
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
    const bool bulk_bg = (s->stride >= w && s->stride <= 1024 &&
                          (size_t)h * s->stride <= sizeof(s->bg_buf));
    const uint32_t bg_row_stride = bulk_bg ? s->stride : 1024;
    if (bulk_bg) {
        address_space_read(&address_space_memory, s->fb_base,
                           MEMTXATTRS_UNSPECIFIED, s->bg_buf,
                           (size_t)h * s->stride);
    } else {
        for (y = 0; y < h; y++) {
            address_space_read(&address_space_memory,
                               s->fb_base + (uint64_t)y * s->stride,
                               MEMTXATTRS_UNSPECIFIED,
                               s->bg_buf + (size_t)y * 1024, w);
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

    for (y = 0; y < h; y++) {
        uint8_t *dst = (uint8_t *)surface_data(surface) + y * surface_stride(surface);
        const uint8_t *line = s->bg_buf + (size_t)y * bg_row_stride;
        const bool in_gw = gw_on && y >= gw_y0 && y < gw_y1 && gw_x1 > gw_x0;
        const uint8_t *gwline = in_gw
            ? (s->gw_buf + (size_t)(y - gw_y0) * gw_row_stride)
            : NULL;

        if (bpp == 32) {
            for (uint32_t x = 0; x < w; x++) {
                row32[x] = 0xff000000u | s->bg_pal_rgb[line[x]];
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
            if (force || memcmp(dst, row32, row_bytes) != 0) {
                memcpy(dst, row32, row_bytes);
                if ((int)y < dirty_y0) {
                    dirty_y0 = (int)y;
                }
                dirty_y1 = (int)y;
            }
        } else {
            for (uint32_t x = 0; x < w; x++) {
                uint32_t rgb = s->bg_pal_rgb[line[x]];
                row16[x] = ((rgb >> 8) & 0xf800) |
                           ((rgb >> 5) & 0x07e0) |
                           ((rgb >> 3) & 0x001f);
            }
            if (in_gw) {
                for (uint32_t x = gw_x0; x < gw_x1; x++) {
                    uint8_t gi = gwline[x - gw_x0];
                    if (!ck_en || ((s->regs[GW_PALETTE / 4 + gi] & 0x3ffffu) != ck_rgb)) {
                        uint32_t rgb = x32_panel_blend(s, s->bg_pal_rgb[line[x]],
                                                       s->gw_pal_rgb[gi]);
                        row16[x] = ((rgb >> 8) & 0xf800) |
                                   ((rgb >> 5) & 0x07e0) |
                                   ((rgb >> 3) & 0x001f);
                    }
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

/* One modelled frame: assert BOF/EOF (and graphic-window equivalents),
 * then scan out the plane.  IRQ stays asserted until LISR is read. */
static void x32_panel_frame(void *opaque)
{
    X32PanelState *s = X32_PANEL(opaque);
    uint32_t bits = LCDC_BOF | LCDC_EOF;

    s->frames++;
    if (s->gw_enabled) {
        bits |= LCDC_GW_BOF | LCDC_GW_EOF;
    }
    x32_panel_set_status(s, bits);
    /* Scanout runs from x32_panel_update() (gfx_update) so idle/headless
     * guests don't spend BQL time converting 384k pixels 60 times a second. */

    if (s->trace_enabled) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "X32LCDC frame %" PRIu64 " LISR=%08x LIER=%08x irq=%d\n",
                      s->frames, s->regs[LISR / 4], s->regs[LIER / 4],
                      x32_panel_irq_level(s));
    }

    timer_mod(s->frame_timer,
              qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 1000 / X32_PANEL_FRAME_HZ);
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

    s->frame_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL, x32_panel_frame, s);
    timer_mod(s->frame_timer,
              qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 1000 / X32_PANEL_FRAME_HZ);
}

static const Property x32_panel_properties[] = {
    DEFINE_PROP_UINT32("fb-base", X32PanelState, fb_base, 0x83f00000),
    DEFINE_PROP_UINT32("width", X32PanelState, width, 800),
    DEFINE_PROP_UINT32("height", X32PanelState, height, 480),
    DEFINE_PROP_UINT32("stride", X32PanelState, stride, 1024),
};

static void x32_panel_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = x32_panel_realize;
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
