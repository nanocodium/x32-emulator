#!/usr/bin/env python3
"""Add temporary ESDHC debug instrumentation to the QEMU tree."""
import pathlib

p = pathlib.Path("/root/qemu/hw/sd/fsl_esdhc.c")
t = p.read_text()
if "ESDHC_DBG" in t:
    print("already instrumented")
    raise SystemExit

t = t.replace(
    "#define ESDHC_MAX_BLOCK     0x2000",
    '#define ESDHC_MAX_BLOCK     0x2000\n\n'
    '#define ESDHC_DBG(...) do { if (getenv("X32_ESDHC_DEBUG")) fprintf(stderr, __VA_ARGS__); } while (0)',
)
t = t.replace(
    "    cmd = (s->xfertyp & XFERTYP_CMDINX_MASK) >> 24;",
    '    cmd = (s->xfertyp & XFERTYP_CMDINX_MASK) >> 24;\n'
    '    ESDHC_DBG("ESDHC cmd=%u arg=%08x xfer=%08x blkattr=%08x\\n", cmd, s->cmdarg, s->xfertyp, s->blkattr);',
)
t = t.replace(
    "    s->blk_len = s->blk_size;\n    s->blk_pos = 0;\n    sdbus_read_data(&s->sdbus, s->blk, s->blk_len);",
    "    s->blk_len = s->blk_size;\n    s->blk_pos = 0;\n"
    '    ESDHC_DBG("  fetch block left=%u open=%d size=%u\\n", s->blocks_left, s->open_ended, s->blk_size);\n'
    "    sdbus_read_data(&s->sdbus, s->blk, s->blk_len);",
)
t = t.replace(
    "    sdbus_do_command(&s->sdbus, &req, resp);\n    s->auto_cmd12 = false;",
    '    ESDHC_DBG("  auto CMD12\\n");\n'
    "    sdbus_do_command(&s->sdbus, &req, resp);\n    s->auto_cmd12 = false;",
)
p.write_text(t)
print("instrumented")
