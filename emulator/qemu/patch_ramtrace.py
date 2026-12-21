#!/usr/bin/env python3
"""Add an opt-in physical RAM write trace to QEMU's direct RAM path."""
import os
import pathlib

Q = pathlib.Path(os.environ.get("QEMU_DIR", "/root/qemu"))
p = Q / "system/physmem.c"
t = p.read_text()
needle = "        memmove(ram_ptr, buf, *l);\n        invalidate_and_set_dirty(mr, mr_addr, *l);"
replacement = """        static int x32_trace_on = -1;
        static int x32_trace_all = -1;
        static unsigned x32_trace_count;
        if (x32_trace_on < 0) {
            x32_trace_on = getenv("X32_RAM_TRACE") != NULL;
            x32_trace_all = getenv("X32_RAM_TRACE_ALL") != NULL;
        }
        if (__builtin_expect(x32_trace_on, 0) && x32_trace_count++ < 200 &&
             (x32_trace_all ||
              (mr_addr <= 0x81d62258ULL &&
               mr_addr + *l > 0x81d62258ULL))) {
            uint64_t value = ldn_he_p(buf, MIN(*l, 8));
            fprintf(stderr, \"X32_RAM_TRACE phys=%\" HWADDR_PRIx
                    \" region=%s off=%\" HWADDR_PRIx
                    \" len=%\" HWADDR_PRIx \" value=%\" PRIx64,
                    mr_addr, memory_region_name(mr), mr_addr, *l, value);
#ifdef CONFIG_TCG
            if (current_cpu) {
                fprintf(stderr, \" pc=%\" PRIx64,
                        current_cpu->cc->get_pc(current_cpu));
            }
#endif
            fputc('\\n', stderr);
        }
        memmove(ram_ptr, buf, *l);
        invalidate_and_set_dirty(mr, mr_addr, *l);"""
if "X32_RAM_TRACE phys=" in t:
    t = t.replace('if (getenv("X32_RAM_TRACE") &&\n            (mr_addr & 0x0fffffffULL) <= 0x01d62258ULL &&\n            (mr_addr & 0x0fffffffULL) + *l > 0x01d62258ULL) {',
                  'static unsigned x32_trace_count;\n'
                  '        if (getenv("X32_RAM_TRACE") && x32_trace_count++ < 200 &&\n'
                  '            getenv("X32_RAM_TRACE_ALL")) {')
    t = t.replace("mr_addr <= 0x81d62258ULL &&\n            mr_addr + *l > 0x81d62258ULL",
                  "(mr_addr & 0x0fffffffULL) <= 0x01d62258ULL &&\n            (mr_addr & 0x0fffffffULL) + *l > 0x01d62258ULL")
    t = t.replace('cpu_get_pc(current_cpu)',
                  'current_cpu->cc->get_pc(current_cpu)')
    p.write_text(t)
    print("physmem.c: already patched")
elif needle not in t:
    raise SystemExit("physmem.c: RAM write pattern not found")
else:
    p.write_text(t.replace(needle, replacement, 1))
    print("physmem.c: patched")
