"""X32: wire FPGA DONE (GPIO1 pin 2) from x32-fpga's real `done` IRQ line."""
import os
import pathlib

Q = pathlib.Path(os.environ.get("QEMU_DIR", "/root/qemu"))
p = Q / "hw/arm/fsl-imx25.c"
s = p.read_text()

old_fpga = """    /* X32 FPGA SPI slave on CSPI2 (index 1) */
    {
        BusState *spi_bus = qdev_get_child_bus(DEVICE(&s->cspi[1]), "spi");
        DeviceState *fpga = qdev_new("x32-fpga");
        qdev_realize_and_unref(fpga, spi_bus, &error_abort);
    }"""

new_fpga = """    /* X32 FPGA SPI slave on CSPI2 (index 1) */
    {
        BusState *spi_bus = qdev_get_child_bus(DEVICE(&s->cspi[1]), "spi");
        DeviceState *fpga = qdev_new("x32-fpga");
        qdev_realize_and_unref(fpga, spi_bus, &error_abort);
        /* Drive GPIO1.2 (FPGA_DONE) directly from x32-fpga configured state. */
        qdev_connect_gpio_out_named(fpga, "done", 0,
                                    qdev_get_gpio_in(DEVICE(&s->gpio[0]), 2));
    }"""

if old_fpga in s:
    s = s.replace(old_fpga, new_fpga, 1)
elif "qdev_connect_gpio_out_named(fpga, \"done\"" not in s:
    import sys
    print("FATAL: expected x32-fpga block not found in hw/arm/fsl-imx25.c")
    sys.exit(1)

old_timer = """    /*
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
if old_timer in s:
    s = s.replace(old_timer, "", 1)

old_helper = """
static void x32_gpio_done_raise(void *opaque)
{
    qemu_irq_raise(*(qemu_irq *)opaque);
}
"""
if old_helper in s:
    s = s.replace(old_helper, "", 1)

p.write_text(s)
print("patched fsl-imx25.c (real x32-fpga done -> GPIO1.2)")
