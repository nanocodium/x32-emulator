#!/usr/bin/env python3
import pathlib
p = pathlib.Path("/root/qemu/hw/ssi/x32_fpga.c")
t = p.read_text()
if "migration/vmstate.h" not in t:
    t = t.replace('#include "hw/ssi/x32_fpga.h"',
                  '#include "migration/vmstate.h"\n#include "hw/ssi/x32_fpga.h"')
    p.write_text(t)
    pathlib.Path("/mnt/d/x32/emulator/qemu/x32_fpga.c").write_text(t)
    print("fixed includes")
else:
    print("already fixed")
