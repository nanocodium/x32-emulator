#!/usr/bin/env python3
"""Wire a minimal Microchip MCP7940N-compatible I2C RTC onto i.MX25 I2C1 (0x6F).

Without an I2C slave at 0x6F (write 0xDE / read 0xDF), imx_i2c returns 0xFF
for every read, which the X32 firmware decodes in BCD as 45:85:85 and 45/25/2000.

Attaches directly inside hw/arm/imx25_pdk.c so no meson.build edits are needed.
"""
import os
from pathlib import Path

QEMU_DIR = Path(os.environ.get("QEMU_DIR", str(Path.home() / "qemu")))
TARGET = QEMU_DIR / "hw/arm/imx25_pdk.c"

RTC_CODE = r"""
/* X32 MCP7940N-compatible I2C RTC slave at 0x6F on I2C1 (0x43F80000). */
#include "qemu/timer.h"
#include "qemu/cutils.h"
#include <time.h>

#define TYPE_X32_MCP7940 "x32-mcp7940"
#define X32_MCP7940_ADDR 0x6F

typedef struct X32Mcp7940State {
    I2CSlave parent_obj;
    uint8_t ptr;
    bool got_ptr;
    int64_t time_offset;
    uint8_t regs[0x60];
} X32Mcp7940State;

OBJECT_DECLARE_SIMPLE_TYPE(X32Mcp7940State, X32_MCP7940)

static inline uint8_t x32_to_bcd(int v)
{
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

static inline int x32_from_bcd(uint8_t b)
{
    return ((b >> 4) & 0xF) * 10 + (b & 0xF);
}

static void x32_mcp7940_refresh(X32Mcp7940State *s)
{
    time_t now = time(NULL) + (time_t)s->time_offset;
    struct tm tm_buf;
#ifdef _WIN32
    localtime_s(&tm_buf, &now);
#else
    localtime_r(&now, &tm_buf);
#endif
    int year = tm_buf.tm_year + 1900;
    int y2 = (year >= 2000) ? (year - 2000) % 100 : 0;
    int wday = tm_buf.tm_wday + 1; /* MCP7940: 1..7 */
    bool leap = ((year % 4 == 0) && (year % 100 != 0)) || (year % 400 == 0);

    s->regs[0x00] = x32_to_bcd(tm_buf.tm_sec) | 0x80;            /* ST = 1 */
    s->regs[0x01] = x32_to_bcd(tm_buf.tm_min);
    s->regs[0x02] = x32_to_bcd(tm_buf.tm_hour) & 0x3F;           /* 24-hour mode */
    s->regs[0x03] = (uint8_t)((wday & 0x07) | 0x20 | 0x08);      /* OSCRUN + VBATEN */
    s->regs[0x04] = x32_to_bcd(tm_buf.tm_mday);
    s->regs[0x05] = (uint8_t)(x32_to_bcd(tm_buf.tm_mon + 1) | (leap ? 0x20 : 0x00));
    s->regs[0x06] = x32_to_bcd(y2);
}

static int x32_mcp7940_event(I2CSlave *i2c, enum i2c_event event)
{
    X32Mcp7940State *s = X32_MCP7940(i2c);
    if (event == I2C_START_SEND) {
        s->got_ptr = false;
    } else if (event == I2C_START_RECV) {
        x32_mcp7940_refresh(s);
    }
    return 0;
}

static uint8_t x32_mcp7940_rx(I2CSlave *i2c)
{
    X32Mcp7940State *s = X32_MCP7940(i2c);
    uint8_t v = s->regs[s->ptr % sizeof(s->regs)];
    s->ptr = (uint8_t)((s->ptr + 1) % sizeof(s->regs));
    return v;
}

static int x32_mcp7940_tx(I2CSlave *i2c, uint8_t data)
{
    X32Mcp7940State *s = X32_MCP7940(i2c);
    if (!s->got_ptr) {
        s->ptr = data;
        s->got_ptr = true;
        return 0;
    }
    uint8_t reg = s->ptr % sizeof(s->regs);
    s->regs[reg] = data;
    if (reg <= 0x06) {
        /* Update offset relative to host clock when guest sets date/time. */
        struct tm tm_new = {0};
        tm_new.tm_sec = x32_from_bcd(s->regs[0x00] & 0x7F);
        tm_new.tm_min = x32_from_bcd(s->regs[0x01] & 0x7F);
        tm_new.tm_hour = x32_from_bcd(s->regs[0x02] & 0x3F);
        tm_new.tm_mday = x32_from_bcd(s->regs[0x04] & 0x3F);
        tm_new.tm_mon = x32_from_bcd(s->regs[0x05] & 0x1F) - 1;
        tm_new.tm_year = x32_from_bcd(s->regs[0x06]) + 100;
        tm_new.tm_isdst = -1;
        if (tm_new.tm_mon >= 0 && tm_new.tm_mon <= 11 &&
            tm_new.tm_mday >= 1 && tm_new.tm_mday <= 31 &&
            tm_new.tm_hour >= 0 && tm_new.tm_hour <= 23 &&
            tm_new.tm_min >= 0 && tm_new.tm_min <= 59 &&
            tm_new.tm_sec >= 0 && tm_new.tm_sec <= 59) {
            time_t want = mktime(&tm_new);
            if (want != (time_t)-1) {
                s->time_offset = (int64_t)(want - time(NULL));
            }
        }
    }
    s->ptr = (uint8_t)((s->ptr + 1) % sizeof(s->regs));
    return 0;
}

static void x32_mcp7940_realize(DeviceState *dev, Error **errp)
{
    X32Mcp7940State *s = X32_MCP7940(dev);
    s->time_offset = 0;
    s->ptr = 0;
    s->got_ptr = false;
    x32_mcp7940_refresh(s);
}

static void x32_mcp7940_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *k = I2C_SLAVE_CLASS(klass);
    dc->realize = x32_mcp7940_realize;
    k->event = x32_mcp7940_event;
    k->recv = x32_mcp7940_rx;
    k->send = x32_mcp7940_tx;
}

static const TypeInfo x32_mcp7940_info = {
    .name = TYPE_X32_MCP7940,
    .parent = TYPE_I2C_SLAVE,
    .instance_size = sizeof(X32Mcp7940State),
    .class_init = x32_mcp7940_class_init,
};

static void x32_mcp7940_register_types(void)
{
    type_register_static(&x32_mcp7940_info);
}

type_init(x32_mcp7940_register_types)
"""

ATTACH_SNIPPET = """
    /* X32 MCP7940N RTC on I2C1 (0x6F) so guest date/time matches host clock. */
    {
        I2CBus *i2c1 = (I2CBus *)qdev_get_child_bus(DEVICE(&s->soc.i2c[0]), "i2c");
        if (i2c1) {
            i2c_slave_create_simple(i2c1, TYPE_X32_MCP7940, X32_MCP7940_ADDR);
        }
    }
"""

def main():
    txt = TARGET.read_text()
    if "TYPE_X32_MCP7940" in txt:
        print("patch_rtc.py: already applied")
        return

    anchor_def = "static void imx25_pdk_init("
    assert anchor_def in txt, "imx25_pdk_init anchor not found in imx25_pdk.c"
    txt = txt.replace(anchor_def, RTC_CODE + "\n" + anchor_def, 1)

    anchor_init = "    if (!qtest_enabled()) {"
    assert anchor_init in txt, "qtest_enabled anchor not found in imx25_pdk.c"
    txt = txt.replace(anchor_init, ATTACH_SNIPPET + "\n" + anchor_init, 1)

    TARGET.write_text(txt)
    print(f"patch_rtc.py: patched {TARGET}")

if __name__ == "__main__":
    main()
