import pathlib

p = pathlib.Path("/root/qemu/hw/ssi/fsl_cspi.c")
s = p.read_text()
old = """        if (!QTAILQ_EMPTY(&BUS(s->spi)->children)) {
            uint32_t rx = ssi_transfer(s->spi, val);
            if (s->rx_count < FSL_CSPI_FIFO_LEN) {
                s->rx_fifo[s->rx_count++] = rx;
            }
        }"""
new = """        if (!QTAILQ_EMPTY(&BUS(s->spi)->children)) {
            uint32_t rx = 0;
            int i;
            for (i = 3; i >= 0; i--) {
                rx = (rx << 8) |
                     (ssi_transfer(s->spi, (val >> (i * 8)) & 0xff) & 0xff);
            }
            if (s->rx_count < FSL_CSPI_FIFO_LEN) {
                s->rx_fifo[s->rx_count++] = rx;
            }
        }"""
assert old in s, "pattern not found"
p.write_text(s.replace(old, new))
print("patched /root/qemu/hw/ssi/fsl_cspi.c")
