/*
 * X32 panel mirror device.
 *
 * The X32 GUI renders into a framebuffer in main memory: physical
 * 0x83F00000, indexed 8-bit pixels, 1024-byte line stride, 800x480.
 * LCDC palette/register storage supplies the firmware-programmed colors;
 * so this device samples that buffer on a timer and feeds a QEMU display
 * console, making the running GUI observable (HMP screendump / VNC).
 *
 * The geometry is a property so it can be corrected once the real display
 * path is modelled.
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
#include "hw/qdev-properties.h"
#include "ui/console.h"
#include "qom/object.h"

#define TYPE_X32_PANEL "x32-panel"
OBJECT_DECLARE_SIMPLE_TYPE(X32PanelState, X32_PANEL)

#define X32_PANEL_REFRESH_MS 100

struct X32PanelState {
    DeviceState parent_obj;

    QemuConsole *con;
    QEMUTimer *timer;

    uint32_t fb_base;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    MemoryRegion lcdc;
    uint32_t regs[0x1000 / 4];
};

static uint64_t x32_panel_read(void *opaque, hwaddr offset, unsigned size)
{
    X32PanelState *s = opaque;
    return s->regs[offset / 4];
}

static void x32_panel_write(void *opaque, hwaddr offset, uint64_t value,
                            unsigned size)
{
    X32PanelState *s = opaque;
    s->regs[offset / 4] = value;
    if (offset == 0 && value) {
        s->fb_base = value;
    }
    if (offset == 8 && value) {
        s->stride = (value & 0x3ff) * 4;
    }
}

static const MemoryRegionOps x32_panel_mmio_ops = {
    .read = x32_panel_read,
    .write = x32_panel_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint32_t x32_panel_color(X32PanelState *s, uint8_t index)
{
    /* Firmware's palette writer packs B:G:R as three 6-bit components. */
    uint32_t v = s->regs[0x800 / 4 + index];
    uint32_t r = v & 63;
    uint32_t g = (v >> 6) & 63;
    uint32_t b = (v >> 12) & 63;
    r = (r << 2) | (r >> 4);
    g = (g << 2) | (g >> 4);
    b = (b << 2) | (b >> 4);
    return (r << 16) | (g << 8) | b;
}

static void x32_panel_refresh(X32PanelState *s)
{
    DisplaySurface *surface = qemu_console_surface(s->con);
    uint8_t line[4096];
    uint32_t y;
    int bpp;

    if (!surface || !surface_data(surface) || s->width > sizeof(line)) {
        return;
    }

    bpp = surface_bits_per_pixel(surface);
    if (bpp != 16 && bpp != 32) {
        return;
    }

    for (y = 0; y < s->height; y++) {
        uint8_t *dst = (uint8_t *)surface_data(surface) + y * surface_stride(surface);
        uint32_t x;

        address_space_read(&address_space_memory, s->fb_base + y * s->stride,
                           MEMTXATTRS_UNSPECIFIED, line, s->width);

        if (bpp == 32) {
            uint32_t *d32 = (uint32_t *)dst;
            for (x = 0; x < s->width; x++) {
                d32[x] = 0xff000000 | x32_panel_color(s, line[x]);
            }
        } else {
            uint16_t *d16 = (uint16_t *)dst;
            for (x = 0; x < s->width; x++) {
                uint32_t rgb = x32_panel_color(s, line[x]);
                d16[x] = ((rgb >> 8) & 0xf800) |
                         ((rgb >> 5) & 0x07e0) | ((rgb >> 3) & 0x001f);
            }
        }
    }

    dpy_gfx_update(s->con, 0, 0, s->width, s->height);
}

static void x32_panel_tick(void *opaque)
{
    X32PanelState *s = X32_PANEL(opaque);

    x32_panel_refresh(s);
    timer_mod(s->timer,
              qemu_clock_get_ms(QEMU_CLOCK_REALTIME) + X32_PANEL_REFRESH_MS);
}

static void x32_panel_update(void *opaque)
{
    x32_panel_refresh(X32_PANEL(opaque));
}

static void x32_panel_invalidate(void *opaque)
{
    /* sampled on the next timer tick */
}

static const GraphicHwOps x32_panel_ops = {
    .invalidate = x32_panel_invalidate,
    .gfx_update = x32_panel_update,
};

static void x32_panel_realize(DeviceState *dev, Error **errp)
{
    X32PanelState *s = X32_PANEL(dev);

    memory_region_init_io(&s->lcdc, OBJECT(s), &x32_panel_mmio_ops, s,
                          "x32-lcdc", 0x1000);
    memory_region_add_subregion_overlap(get_system_memory(), 0x53fbc000,
                                       &s->lcdc, 1);

    s->con = graphic_console_init(dev, 0, &x32_panel_ops, s);
    qemu_console_resize(s->con, s->width, s->height);

    s->timer = timer_new_ms(QEMU_CLOCK_REALTIME, x32_panel_tick, s);
    timer_mod(s->timer,
              qemu_clock_get_ms(QEMU_CLOCK_REALTIME) + X32_PANEL_REFRESH_MS);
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
    dc->desc = "X32 panel framebuffer mirror";
}

static const TypeInfo x32_panel_types[] = {
    {
        .name          = TYPE_X32_PANEL,
        .parent        = TYPE_DEVICE,
        .instance_size = sizeof(X32PanelState),
        .class_init    = x32_panel_class_init,
    },
};

DEFINE_TYPES(x32_panel_types)
