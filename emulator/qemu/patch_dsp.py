#!/usr/bin/env python3
"""Attach the x32 DSP SPI slave stub to CSPI1 (the DSP boot/comm bus)."""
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


shutil.copy(SRC / "x32_dsp.c", Q / "hw/ssi/x32_dsp.c")
shutil.copy(SRC / "x32_dsp.h", Q / "include/hw/ssi/x32_dsp.h")
print("  sources copied")

patch("hw/ssi/Kconfig",
      "config X32_FPGA\n    bool\n    select SSI\n",
      "config X32_FPGA\n    bool\n    select SSI\n\n"
      "config X32_DSP\n    bool\n    select SSI\n")

patch("hw/ssi/meson.build",
      "system_ss.add(when: 'CONFIG_X32_FPGA', if_true: files('x32_fpga.c'))",
      "system_ss.add(when: 'CONFIG_X32_FPGA', if_true: files('x32_fpga.c'))\n"
      "system_ss.add(when: 'CONFIG_X32_DSP', if_true: files('x32_dsp.c'))")

patch("hw/arm/Kconfig",
      "    select X32_FPGA\n",
      "    select X32_FPGA\n    select X32_DSP\n")

patch("hw/arm/fsl-imx25.c",
      "    /* X32 FPGA SPI slave on CSPI2 (index 1) */",
      "    /* X32 DSP SPI slave stub on CSPI1 (index 0) */\n"
      "    {\n"
      "        BusState *spi_bus = qdev_get_child_bus(DEVICE(&s->cspi[0]), \"spi\");\n"
      "        DeviceState *dsp = qdev_new(\"x32-dsp\");\n"
      "        qdev_realize_and_unref(dsp, spi_bus, &error_abort);\n"
      "    }\n\n"
      "    /* X32 FPGA SPI slave on CSPI2 (index 1) */")

print("dsp wiring applied")
