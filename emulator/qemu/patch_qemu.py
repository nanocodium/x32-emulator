#!/usr/bin/env python3
"""Apply the X32 QEMU patches: fsl_esdhc device + i.MX25 machine wiring."""
import os
import pathlib
import shutil
import sys

Q = pathlib.Path(os.environ.get("QEMU_DIR", "/root/qemu"))
SRC = pathlib.Path(__file__).resolve().parent


def patch(path, old, new, required=True):
    p = Q / path
    t = p.read_text()
    if new in t:
        print(f"  {path}: already patched")
        return
    if old not in t:
        if required:
            print(f"FATAL: pattern not found in {path}:\n{old}")
            sys.exit(1)
        print(f"  {path}: pattern absent (optional), skipped")
        return
    p.write_text(t.replace(old, new, 1))
    print(f"  {path}: patched")


# 1. source files
shutil.copy(SRC / "fsl_esdhc.c", Q / "hw/sd/fsl_esdhc.c")
shutil.copy(SRC / "fsl_esdhc.h", Q / "include/hw/sd/fsl_esdhc.h")
print("  sources copied")

# 2. hw/sd/Kconfig
patch("hw/sd/Kconfig",
      "config SDHCI\n    bool\n    select SD\n",
      "config FSL_ESDHC\n    bool\n    select SD\n\nconfig SDHCI\n    bool\n    select SD\n")

# 3. hw/sd/meson.build
patch("hw/sd/meson.build",
      "system_ss.add(when: 'CONFIG_SDHCI', if_true: files('sdhci.c'))",
      "system_ss.add(when: 'CONFIG_SDHCI', if_true: files('sdhci.c'))\n"
      "system_ss.add(when: 'CONFIG_FSL_ESDHC', if_true: files('fsl_esdhc.c'))")

# 4. hw/arm/Kconfig
patch("hw/arm/Kconfig",
      "    select WDT_IMX2\n    select SDHCI\n",
      "    select WDT_IMX2\n    select FSL_ESDHC\n")

# 5. include/hw/arm/fsl-imx25.h
patch("include/hw/arm/fsl-imx25.h",
      '#include "hw/sd/sdhci.h"',
      '#include "hw/sd/fsl_esdhc.h"')
patch("include/hw/arm/fsl-imx25.h",
      "    SDHCIState     esdhc[FSL_IMX25_NUM_ESDHCS];",
      "    FslEsdhcState  esdhc[FSL_IMX25_NUM_ESDHCS];")

# 6. hw/arm/fsl-imx25.c
patch("hw/arm/fsl-imx25.c",
      "#define IMX25_ESDHC_CAPABILITIES     0x07e20000\n\n",
      "")
patch("hw/arm/fsl-imx25.c",
      'object_initialize_child(obj, "sdhc[*]", &s->esdhc[i], TYPE_IMX_USDHC);',
      'object_initialize_child(obj, "sdhc[*]", &s->esdhc[i], TYPE_FSL_ESDHC);')
patch("hw/arm/fsl-imx25.c",
      """        object_property_set_uint(OBJECT(&s->esdhc[i]), "sd-spec-version", 2,
                                 &error_abort);
        object_property_set_uint(OBJECT(&s->esdhc[i]), "capareg",
                                 IMX25_ESDHC_CAPABILITIES, &error_abort);
""",
      "")

print("all patches applied")
