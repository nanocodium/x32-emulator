#!/usr/bin/env python3
"""Regression: interpret the X32 Lattice ECP5 bitstream and cross-check it
against the IDCODE the QEMU x32-fpga device reports on READ_ID (0x41111043).

Usage: fpga_bitstream_regress.py [bitstream]
Default bitstream: <repo>/analysis/decrypted_413/binary/fpga_image_48k_lattice
"""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from fpga_bitstream import parse, Error  # noqa: E402

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
DEFAULT = ROOT / "analysis/decrypted_413/binary/fpga_image_48k_lattice"
QEMU_READ_ID = 0x41111043  # qemu/x32_fpga.h + BRINGUP_NOTES "FPGA ID: 41111043"


def main():
    path = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT
    r = parse(path.read_bytes())
    print("bitstream:  %s" % path)
    print("device:     %s" % r["device"])
    print("IDCODE:     %s (QEMU READ_ID 0x%08x)" % (r["device_id"],
                                                  QEMU_READ_ID))
    print("frames:     %d x %d bits = %d config bits"
          % (r["expected_frames"], r["bits_per_frame"], r["config_bits"]))
    print("commands:   %d" % len(r["commands"]))
    prog = [c for c in r["commands"] if c["op"] in (0x82, 0xb8)][0]
    print("CRC frames: %d / %d verified" % (prog["crc_frames_verified"],
                                            prog["frames"]))
    print("stream:     %d / %d bytes consumed"
          % (r["bytes_consumed"], r["file_size"]))
    checks = [
        (r["device_id"] == "0x%08x" % QEMU_READ_ID, "IDCODE matches QEMU READ_ID"),
        (r["expected_frames"] == 7562, "LFE5U-25 frame count"),
        (r["config_bits"] == 4476704, "config bit count matches header"),
        (prog["crc_frames_verified"] == prog["frames"], "all frame CRC16s"),
        (r["bytes_consumed"] >= r["file_size"] - 8, "whole stream consumed"),
    ]
    for ok, name in checks:
        print("%s %s" % ("PASS" if ok else "FAIL", name))
    if not all(ok for ok, _ in checks):
        return 1
    print("PASS: FPGA bitstream interpreted and verified end-to-end")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Error as e:
        print("FAIL: %s" % e)
        sys.exit(1)
