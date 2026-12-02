#!/usr/bin/env python3
"""Attach the x32 FPGA SPI slave to CSPI2 (the FPGA bus)."""
import os
import pathlib
import shutil
import sys

Q = pathlib.Path(os.environ.get("QEMU_DIR", "/root/qemu"))
SRC = pathlib.Path(__file__).resolve().parent


def patch(path, old, new):
    p = Q / path
    t = p.read_text()
    if old == "    /* initialize 2 x 16 KB ROM */" and 'qdev_new("x32-fpga")' in t:
        print(f"  {path}: FPGA already wired")
        return
    if new in t:
        print(f"  {path}: already patched")
        return
    if old not in t:
        print(f"FATAL: pattern not found in {path}")
        sys.exit(1)
    p.write_text(t.replace(old, new, 1))
    print(f"  {path}: patched")


shutil.copy(SRC / "x32_fpga.c", Q / "hw/ssi/x32_fpga.c")
shutil.copy(SRC / "x32_fpga.h", Q / "include/hw/ssi/x32_fpga.h")
print("  sources copied")

patch("hw/ssi/Kconfig",
      "config FSL_CSPI\n    bool\n    select SSI\n",
      "config FSL_CSPI\n    bool\n    select SSI\n\n"
      "config X32_FPGA\n    bool\n    select SSI\n")

patch("hw/ssi/meson.build",
      "system_ss.add(when: 'CONFIG_FSL_CSPI', if_true: files('fsl_cspi.c'))",
      "system_ss.add(when: 'CONFIG_FSL_CSPI', if_true: files('fsl_cspi.c'))\n"
      "system_ss.add(when: 'CONFIG_X32_FPGA', if_true: files('x32_fpga.c'))")

patch("hw/arm/Kconfig",
      "    select FSL_CSPI\n",
      "    select FSL_CSPI\n    select X32_FPGA\n")

# attach the slave to the CSPI2 bus after the CSPI realise loop
patch("hw/arm/fsl-imx25.c",
      "    /* initialize 2 x 16 KB ROM */",
      "    /* X32 FPGA SPI slave on CSPI2 (index 1) */\n"
      "    {\n"
      "        BusState *spi_bus = qdev_get_child_bus(DEVICE(&s->cspi[1]), \"spi\");\n"
      "        DeviceState *fpga = qdev_new(\"x32-fpga\");\n"
      "        qdev_realize_and_unref(fpga, spi_bus, &error_abort);\n"
      "    }\n\n"
      "    /* initialize 2 x 16 KB ROM */")

print("fpga wiring applied")
