#!/usr/bin/env python3
import pathlib

FORMS = [
    'fprintf(stderr, "CSPI@%08x tx (ctrl=%08x) %02x\\n",\n                    (unsigned)s->iomem.addr, s->ctrl, val & 0xff);',
    'fprintf(stderr, "CSPI@%08x tx (ctrl=%08x) %02x\\n", (unsigned)s->iomem.addr, s->ctrl, val & 0xff);',
]

for p in [pathlib.Path("/root/qemu/hw/ssi/fsl_cspi.c"),
          pathlib.Path("/mnt/d/x32/emulator/qemu/fsl_cspi.c")]:
    t = p.read_text()
    done = False
    for form in FORMS:
        if form in t:
            t = t.replace(form,
                          'fprintf(stderr, "CSPI@%08x tx (ctrl=%08x) %08x\\n",\n'
                          '                    (unsigned)s->iomem.addr, s->ctrl, val);')
            done = True
            break
    p.write_text(t)
    print(p, "updated" if done else "form not found")
