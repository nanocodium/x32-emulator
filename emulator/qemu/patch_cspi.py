#!/usr/bin/env python3
"""Wire the fsl_cspi device into the i.MX25 machine."""
import os
import pathlib
import shutil
import sys

Q = pathlib.Path(os.environ.get("QEMU_DIR", "/root/qemu"))
SRC = pathlib.Path(__file__).resolve().parent


def patch(path, old, new):
    p = Q / path
    t = p.read_text()
    # Later patches insert slave devices between this block and the ROM
    # anchor. Match the wiring itself so rebuilding does not duplicate it.
    if old == "    /* initialize 2 x 16 KB ROM */" and "    /* CSPI */" in t:
        print(f"  {path}: CSPI already wired")
        return
    if new in t:
        print(f"  {path}: already patched")
        return
    if old not in t:
        print(f"FATAL: pattern not found in {path}")
        sys.exit(1)
    p.write_text(t.replace(old, new, 1))
    print(f"  {path}: patched")


shutil.copy(SRC / "fsl_cspi.c", Q / "hw/ssi/fsl_cspi.c")
shutil.copy(SRC / "fsl_cspi.h", Q / "include/hw/ssi/fsl_cspi.h")
print("  sources copied")

patch("hw/ssi/Kconfig",
      "config SSI\n    bool\n",
      "config SSI\n    bool\n\nconfig FSL_CSPI\n    bool\n    select SSI\n")

patch("hw/ssi/meson.build",
      "system_ss.add(when: 'CONFIG_SSI', if_true: files('ssi.c'))",
      "system_ss.add(when: 'CONFIG_SSI', if_true: files('ssi.c'))\n"
      "system_ss.add(when: 'CONFIG_FSL_CSPI', if_true: files('fsl_cspi.c'))")

patch("hw/arm/Kconfig",
      "    select WDT_IMX2\n    select FSL_ESDHC\n",
      "    select WDT_IMX2\n    select FSL_ESDHC\n    select FSL_CSPI\n")

patch("include/hw/arm/fsl-imx25.h",
      "#include \"hw/sd/fsl_esdhc.h\"",
      "#include \"hw/sd/fsl_esdhc.h\"\n#include \"hw/ssi/fsl_cspi.h\"")

patch("include/hw/arm/fsl-imx25.h",
      "    FslEsdhcState  esdhc[FSL_IMX25_NUM_ESDHCS];",
      "    FslEsdhcState  esdhc[FSL_IMX25_NUM_ESDHCS];\n"
      "    FslCspiState   cspi[3];")

patch("include/hw/arm/fsl-imx25.h",
      "#define FSL_IMX25_NUM_ESDHCS",
      "#define FSL_IMX25_NUM_CSPIS 3\n#define FSL_IMX25_NUM_ESDHCS")

# fsl-imx25.c: init children
patch("hw/arm/fsl-imx25.c",
      "    for (i = 0; i < FSL_IMX25_NUM_ESDHCS; i++) {\n"
      "        object_initialize_child(obj, \"sdhc[*]\", &s->esdhc[i], TYPE_FSL_ESDHC);\n"
      "    }",
      "    for (i = 0; i < FSL_IMX25_NUM_ESDHCS; i++) {\n"
      "        object_initialize_child(obj, \"sdhc[*]\", &s->esdhc[i], TYPE_FSL_ESDHC);\n"
      "    }\n\n"
      "    for (i = 0; i < FSL_IMX25_NUM_CSPIS; i++) {\n"
      "        object_initialize_child(obj, \"cspi[*]\", &s->cspi[i], TYPE_FSL_CSPI);\n"
      "    }")

# fsl-imx25.c: realize CSPIs right after the WDT block
patch("hw/arm/fsl-imx25.c",
      "    /* initialize 2 x 16 KB ROM */",
      "    /* CSPI */\n"
      "    for (i = 0; i < FSL_IMX25_NUM_CSPIS; i++) {\n"
      "        static const struct {\n"
      "            hwaddr addr;\n"
      "            unsigned int irq;\n"
      "        } cspi_table[FSL_IMX25_NUM_CSPIS] = {\n"
      "            { 0x43fa4000, 14 }, /* CSPI1 (DSP bus) */\n"
      "            { 0x50004000, 0 },  /* i.MX25 CSPI3 (X32 FPGA bus, 'CSPI2' in notes) */\n"
      "            { 0x50010000, 13 }, /* i.MX25 CSPI2 ('CSPI3' in notes) */\n"
      "        };\n\n"
      "        sysbus_realize(SYS_BUS_DEVICE(&s->cspi[i]), &error_abort);\n"
      "        sysbus_mmio_map(SYS_BUS_DEVICE(&s->cspi[i]), 0, cspi_table[i].addr);\n"
      "        sysbus_connect_irq(SYS_BUS_DEVICE(&s->cspi[i]), 0,\n"
      "                           qdev_get_gpio_in(DEVICE(&s->avic), cspi_table[i].irq));\n"
      "    }\n\n"
      "    /* initialize 2 x 16 KB ROM */")

print("cspi wiring applied")
