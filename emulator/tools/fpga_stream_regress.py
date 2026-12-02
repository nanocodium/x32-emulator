#!/usr/bin/env python3
"""Regression: QEMU x32-fpga interprets the streamed ECP5 configuration.

The firmware packs each bitstream byte into one 32-bit SPI word.  With
X32_FPGA_PARSE=1 the device recovers the byte phase and logs the ECP5 preamble,
the VERIFY_IDCODE payload and the LSC_PROG_INCR_RTI frame count while the
real firmware boots.  Cross-checks the offline parser's results
(tools/fpga_bitstream_regress.py): ID 0x41111043, 7562 frames.

Environment: QEMU, ELF, SD, WORK, MON_PORT, SECS.
"""
import os
import pathlib
import re
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
_DEFAULT_QEMU = "/root/qemu/build/qemu-system-arm"
if not pathlib.Path(_DEFAULT_QEMU).exists() and (pathlib.Path.home() / "qemu/build/qemu-system-arm").exists():
    _DEFAULT_QEMU = str(pathlib.Path.home() / "qemu/build/qemu-system-arm")
QEMU = os.environ.get("QEMU", _DEFAULT_QEMU)
ELF = os.environ.get("ELF", str(ROOT / "run4" / "dcpapp.elf"))
SD = os.environ.get("SD", str(ROOT / "run" / "sd_core.img"))
WORK = pathlib.Path(os.environ.get("WORK", "/tmp/x32-fpga-stream-regress"))
MON = int(os.environ.get("MON_PORT", "4605"))
SECS = int(os.environ.get("SECS", "45"))


def main():
    WORK.mkdir(parents=True, exist_ok=True)
    serial = WORK / "serial.log"
    log = WORK / "qemu.log"
    for f in (serial, log):
        f.unlink(missing_ok=True)
    env = dict(os.environ, X32_FPGA_PARSE="1")
    cmd = [QEMU, "-M", "imx25-pdk", "-kernel", str(ELF), "-display", "none",
           "-monitor", f"tcp:127.0.0.1:{MON},server,nowait",
           "-serial", "file:" + str(serial),
           "-drive", f"if=sd,index=0,format=raw,file={SD}",
           "-d", "guest_errors,unimp", "-D", str(log), "-no-reboot"]
    print("booting:", " ".join(cmd), flush=True)
    p = subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    try:
        for _ in range(SECS * 2):
            time.sleep(0.5)
            if serial.exists() and "Board #13: EVALUATION" in serial.read_text(
                    errors="replace"):
                break
        time.sleep(8)
    finally:
        p.terminate()
        p.wait(timeout=10)

    text = log.read_text(errors="replace")
    preamble = re.search(r"X32FPGA ECP5 preamble at byte (\d+) \(phase (\d)\)",
                         text)
    idcode = re.search(r"X32FPGA VERIFY_IDCODE ([0-9a-f]{8})", text)
    prog = re.search(r"X32FPGA PROG_INCR_RTI frames=(\d+) bytes=(\d+) "
                     r"configured=(\d)", text)
    done = re.search(r"X32FPGA config done: preamble=(\d) idcode=(\d) "
                     r"frames=(\d+)", text)
    stat = re.search(r"X32FPGA LSC_READ_STATUS -> 00000100 \(DONE=1\)", text)
    reg_scans = len(re.findall(r"X32FPGA REG SCAN", text))
    reg_writes = len(re.findall(r"X32FPGA REG WRITE", text))
    table_writes = len(re.findall(r"X32FPGA TABLE WRITE", text))
    boot = "Board #13: EVALUATION" in serial.read_text(errors="replace")
    print("preamble:", preamble.groups() if preamble else None)
    print("IDCODE:  ", idcode.group(1) if idcode else None)
    print("program: ", prog.groups() if prog else None)
    print("summary: ", done.groups() if done else None)
    print("STAT DONE:", bool(stat))
    print("configured-logic accesses: reg_scans=%d reg_writes=%d table_writes=%d"
          % (reg_scans, reg_writes, table_writes))
    print("boot:    ", boot)
    checks = [
        (bool(preamble), "ECP5 preamble detected in SPI stream"),
        (bool(idcode) and idcode.group(1) == "41111043",
         "IDCODE 41111043 matches QEMU READ_ID/offline parser"),
        (bool(prog) and prog.group(1) == "7562", "frame count 7562"),
        (bool(prog) and prog.group(3) == "1", "configuration marked valid"),
        (bool(done) and done.group(1) == "1" and done.group(2) == "1",
         "preamble+IDCODE in config summary"),
        (bool(stat), "LSC_READ_STATUS reports DONE from real configuration"),
        (reg_scans > 0, "configured FPGA register scans decoded"),
        (reg_writes > 0, "configured FPGA register writes decoded"),
        (table_writes > 0, "configured FPGA routing-table writes decoded"),
        (boot, "guest boot completed with interpreted bitstream"),
    ]
    for ok, name in checks:
        print("%s %s" % ("PASS" if ok else "FAIL", name))
    if not all(ok for ok, _ in checks):
        return 1
    print("PASS: x32-fpga consumes and interprets the configured bitstream")
    return 0


if __name__ == "__main__":
    sys.exit(main())
