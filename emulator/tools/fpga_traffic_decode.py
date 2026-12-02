#!/usr/bin/env python3
"""Decode CSPI2 (FPGA bus) traffic recorded with X32_CSPI2_REC.

The log format is "t_ns cs word reply" per 32-bit SPI word.  The first
LSC_READ_STATUS (0x3c000000) marks the end of the ECP5 bitstream; everything
after it is the firmware talking to the *configured* FPGA: register-block
scans (command bytes 0xc0..0xcf with addresses 0x000600NN), control opcodes
(0x01, 0x0b, 0x0e, 0x19, 0x21) and table writes (0x000700NN).

This tool summarises those families, providing the protocol inventory needed
to model configured FPGA logic (audio routing / AES50) behind x32-fpga.

Usage: fpga_traffic_decode.py <cspi2.log>
"""
import collections
import sys


def decode(path):
    rows = []
    for line in open(path, errors="replace"):
        p = line.split()
        if len(p) < 4:
            continue
        rows.append((int(p[0]), int(p[1]), int(p[2], 16), int(p[3], 16)))
    # bitstream ends at the first 0x3C status read after >100k words
    cut = 0
    for i, r in enumerate(rows):
        if i > 100000 and (r[2] >> 24) == 0x3c:
            cut = i + 1
            break
    cfg = rows[:cut]
    runtime = rows[cut:]
    fam = collections.Counter()
    regs = collections.Counter()
    tables = collections.Counter()
    for _, _, w, _ in runtime:
        op = w >> 24
        if 0xc0 <= op <= 0xcf:
            fam["reg_scan_0xcN"] += 1
        elif op == 0x00 and 0x00060000 <= w <= 0x000600ff:
            regs[hex(w)] += 1
        elif op == 0x00 and 0x00070000 <= w <= 0x0007ffff:
            tables[hex(w)] += 1
        elif op in (0x01, 0x0b, 0x0e, 0x19, 0x21, 0x26):
            fam["op_%02x" % op] += 1
        elif w == 0:
            fam["zero"] += 1
        else:
            fam["other"] += 1
    return {
        "total": len(rows), "config_words": len(cfg),
        "runtime_words": len(runtime), "families": fam,
        "registers": regs, "table_addrs": tables,
    }


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    d = decode(sys.argv[1])
    print("log:            %s" % sys.argv[1])
    print("total words:    %d" % d["total"])
    print("config words:   %d" % d["config_words"])
    print("runtime words:  %d" % d["runtime_words"])
    print("runtime families:")
    for k, v in d["families"].most_common():
        print("  %-16s %d" % (k, v))
    print("register scan addresses: %d distinct" % len(d["registers"]))
    print("  ", sorted(d["registers"])[:24])
    print("table write addresses:   %d distinct" % len(d["table_addrs"]))
    print("  ", sorted(d["table_addrs"])[:16])
    return 0


if __name__ == "__main__":
    sys.exit(main())
