#!/usr/bin/env python3
"""Add an instance index to fsl_cspi for tracing."""
import os
import pathlib

Q = pathlib.Path(os.environ.get("QEMU_DIR", "/root/qemu"))

# header: add property field
p = Q / "include/hw/ssi/fsl_cspi.h"
t = p.read_text()
if "cspi_index" not in t:
    t = t.replace("    uint32_t last_tx;\n    bool busy;",
                  "    uint32_t last_tx;\n    bool busy;\n    uint8_t cspi_index;")
    p.write_text(t)
    print("header updated")

# source: include qdev properties, define property, log index
p = Q / "hw/ssi/fsl_cspi.c"
t = p.read_text()
if "cspi_index" not in t:
    t = t.replace('#include "hw/ssi/fsl_cspi.h"',
                  '#include "hw/qdev-properties.h"\n#include "hw/ssi/fsl_cspi.h"')
    t = t.replace('fprintf(stderr, "CSPI tx (ctrl=%08x) %02x\\n", s->ctrl, val & 0xff);',
                  'fprintf(stderr, "CSPI%u tx (ctrl=%08x) %02x\\n", s->cspi_index, s->ctrl, val & 0xff);')
    t = t.replace("""static void fsl_cspi_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
""",
                  """static const Property fsl_cspi_properties[] = {
    DEFINE_PROP_UINT8("cspi-index", FslCspiState, cspi_index, 0),
};

static void fsl_cspi_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_props(dc, fsl_cspi_properties);
""")
    p.write_text(t)
    print("source updated")

# machine: set the index before realize
p = Q / "hw/arm/fsl-imx25.c"
t = p.read_text()
if 'cspi-index' not in t:
    t = t.replace("        sysbus_realize(SYS_BUS_DEVICE(&s->cspi[i]), &error_abort);",
                  "        object_property_set_uint(OBJECT(&s->cspi[i]), \"cspi-index\", i,\n"
                  "                                 &error_abort);\n"
                  "        sysbus_realize(SYS_BUS_DEVICE(&s->cspi[i]), &error_abort);")
    p.write_text(t)
    print("machine updated")
print("done")
