"""X32 bring-up: drive GPIO1 pin 2 (FPGA DONE) high, after machine reset."""
import os
import pathlib

Q = pathlib.Path(os.environ.get("QEMU_DIR", "/root/qemu"))
p = Q / "hw/arm/fsl-imx25.c"
s = p.read_text()

old = """    /*
     * X32 bring-up: the FPGA DONE pin is sensed on GPIO1 bit 2. The FPGA is
     * not modelled yet; hold the pin high so the firmware's boot check passes.
     */
    qemu_irq_raise(qdev_get_gpio_in(DEVICE(&s->gpio[0]), 2));
"""

new = """    /*
     * X32 bring-up: the FPGA DONE pin is sensed on GPIO1 bit 2. The FPGA is
     * not modelled yet; a timer raises the input line just after machine
     * reset (a direct raise here would be wiped by the device reset).
     */
    {
        static qemu_irq x32_done_irq;
        static QEMUTimer *x32_done_timer;

        x32_done_irq = qdev_get_gpio_in(DEVICE(&s->gpio[0]), 2);
        x32_done_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL,
                                      x32_gpio_done_raise, &x32_done_irq);
        timer_mod(x32_done_timer,
                  qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 50);
    }
"""
if new not in s:
    if old in s:
        s = s.replace(old, new)
    else:
        anchor_rom = "    /* initialize 2 x 16 KB ROM */"
        assert anchor_rom in s, "ROM anchor not found in fsl-imx25.c"
        s = s.replace(anchor_rom, new + "\n" + anchor_rom, 1)

helper = """
static void x32_gpio_done_raise(void *opaque)
{
    qemu_irq_raise(*(qemu_irq *)opaque);
}
"""
if "static void x32_gpio_done_raise" not in s:
    anchor = "static void fsl_imx25_init(Object *obj)"
    assert anchor in s
    s = s.replace(anchor, helper + "\n" + anchor)

if '#include "qemu/timer.h"' not in s:
    s = s.replace('#include "qemu/osdep.h"',
                  '#include "qemu/osdep.h"\n#include "qemu/timer.h"')

p.write_text(s)
print("patched fsl-imx25.c (deferred GPIO1.2 raise)")
