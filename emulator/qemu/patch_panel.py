#!/usr/bin/env python3
"""Add the x32-panel framebuffer mirror device to the machine."""
import os
import pathlib
import shutil
import sys

Q = pathlib.Path(os.environ.get("QEMU_DIR", "/root/qemu"))
SRC = pathlib.Path(__file__).resolve().parent


def patch(path, old, new):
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


shutil.copy(SRC / "x32_panel.c", Q / "hw/display/x32_panel.c")
print("  source copied")

patch("hw/display/Kconfig",
      "config FRAMEBUFFER\n    bool\n",
      "config FRAMEBUFFER\n    bool\n\n"
      "config X32_PANEL\n    bool\n")

patch("hw/display/meson.build",
      "system_ss.add(when: 'CONFIG_FRAMEBUFFER', if_true: files('framebuffer.c'))",
      "system_ss.add(when: 'CONFIG_FRAMEBUFFER', if_true: files('framebuffer.c'))\n"
      "system_ss.add(when: 'CONFIG_X32_PANEL', if_true: files('x32_panel.c'))")

patch("hw/arm/Kconfig",
      "    select X32_DSP\n",
      "    select X32_DSP\n    select X32_PANEL\n")

patch("hw/arm/fsl-imx25.c",
      "    /* X32 DSP SPI slave stub on CSPI1 (index 0) */",
      "    /* X32 LCDC / panel mirror; IRQ 39 (imx25.dtsi lcdc). */\n"
      "    {\n"
      "        DeviceState *panel = qdev_new(\"x32-panel\");\n"
      "        sysbus_realize_and_unref(SYS_BUS_DEVICE(panel), &error_abort);\n"
      "        sysbus_connect_irq(SYS_BUS_DEVICE(panel), 0,\n"
      "                           qdev_get_gpio_in(DEVICE(&s->avic), 39));\n"
      "    }\n\n"
      "    /* X32 DSP SPI slave stub on CSPI1 (index 0) */")

print("panel wiring applied")
