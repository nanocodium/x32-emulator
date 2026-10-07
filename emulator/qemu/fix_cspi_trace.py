#!/usr/bin/env python3
"""Log the physical base address in CSPI traces (robust vs. index property)."""
import pathlib

for p in [pathlib.Path("/root/qemu/hw/ssi/fsl_cspi.c"),
          pathlib.Path("/mnt/d/x32/emulator/qemu/fsl_cspi.c")]:
    t = p.read_text()
    if "CSPI%u tx" in t:
        t = t.replace('fprintf(stderr, "CSPI%u tx (ctrl=%08x) %02x\\n", s->cspi_index, s->ctrl, val & 0xff);',
                      'fprintf(stderr, "CSPI@%08x tx (ctrl=%08x) %02x\\n",\n'
                      '                    (unsigned)s->iomem.addr, s->ctrl, val & 0xff);')
    p.write_text(t)
print("trace updated")
