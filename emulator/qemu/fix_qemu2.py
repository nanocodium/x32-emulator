#!/usr/bin/env python3
"""Fix: remove SDHCI-specific property setup from fsl-imx25.c."""
import os
import pathlib
import sys

Q = pathlib.Path(os.environ.get("QEMU_DIR", "/root/qemu"))
p = Q / "hw/arm/fsl-imx25.c"
t = p.read_text()

block = """        object_property_set_uint(OBJECT(&s->esdhc[i]), "sd-spec-version", 2,
                                 &error_abort);
        object_property_set_uint(OBJECT(&s->esdhc[i]), "capareg",
                                 IMX25_ESDHC_CAPABILITIES, &error_abort);
"""
if block in t:
    t = t.replace(block, "")
    print("removed sd-spec-version/capareg property calls")
else:
    print("property block not present (ok)")

define = "#define IMX25_ESDHC_CAPABILITIES     0x07e20000\n\n"
if define in t:
    t = t.replace(define, "")
    print("removed unused capabilities define")

p.write_text(t)
print("done")
