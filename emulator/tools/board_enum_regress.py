#!/usr/bin/env python3
"""Regression: X32 Board #0..#13 enumeration over UART3 (expansion/converter/card/AES50)
and UART2 (surface MCUs: userctrl, chedit, fader_l, fader_m, fader_r).

Boots the real firmware with the patched QEMU and verifies that all 14 board slots
enumerate with their valid hardware identities and firmware versions (zero 'n/a' boards):
  - Board #0:  4.13 (main firmware)
  - Board #1..4: xlr8 A1.0 (UART3 *0I#..*3I#)
  - Board #5:  aux A1.0 (UART3 *4I#)
  - Board #6:  aes50 A1.0 (UART3 *5I#)
  - Board #7:  userctrl A1.9 (UART2 id=0 cmd=0x42, matches userctrl_A.bin)
  - Board #8:  chedit A1.8 (UART2 id=1 cmd=0x42, matches chedit_A.bin)
  - Board #9:  fader_l A1.9 (UART2 id=4 cmd=0x42, matches fader_l_A.bin)
  - Board #10: fader_m A1.9 (UART2 id=5 cmd=0x42, matches fader_m_A.bin)
  - Board #11: fader_r A1.9 (UART2 id=8 cmd=0x42, matches fader_r_A.bin)
  - Board #12: x-usb A10 (UART3 *8I# — expansion card slot)
  - Board #13: EVALUATION (or configured SN)

Environment overrides: QEMU, ELF, SD, WORK, MON_PORT, SECS.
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
WORK = pathlib.Path(os.environ.get("WORK", "/tmp/x32-board-enum-regress"))
MON = int(os.environ.get("MON_PORT", "4611"))
SECS = int(os.environ.get("SECS", "55"))

EXPECTED = {
    0:  "4.13",
    1:  "xlr8 A1.0",
    2:  "xlr8 A1.0",
    3:  "xlr8 A1.0",
    4:  "xlr8 A1.0",
    5:  "aux A1.0",
    6:  "aes50 A1.0",
    7:  "userctrl A1.9",
    8:  "chedit A1.8",
    9:  "fader_l A1.9",
    10: "fader_m A1.9",
    11: "fader_r A1.9",
    12: "x-usb A10",
    13: "EVALUATION",
}


def main():
    WORK.mkdir(parents=True, exist_ok=True)
    serial = WORK / "serial.log"
    log = WORK / "qemu.log"
    for f in (serial, log):
        f.unlink(missing_ok=True)

    cmd = [QEMU, "-M", "imx25-pdk", "-kernel", str(ELF), "-display", "none",
           "-monitor", f"tcp:127.0.0.1:{MON},server,nowait",
           "-serial", "file:" + str(serial),
           "-drive", f"if=sd,index=0,format=raw,file={SD}",
           "-d", "guest_errors,unimp", "-D", str(log), "-no-reboot"]
    print("booting:", " ".join(cmd), flush=True)
    p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    try:
        for _ in range(SECS * 2):
            time.sleep(0.5)
            if serial.exists() and "Board #13:" in serial.read_text(
                    errors="replace"):
                break
        time.sleep(1)
    finally:
        p.terminate()
        p.wait(timeout=10)

    stext = serial.read_text(errors="replace") if serial.exists() else ""
    boards = {}
    for m in re.finditer(r"Board #(\d+):\s*(.+)", stext):
        boards[int(m.group(1))] = m.group(2).strip()

    all_ok = True
    for idx in range(14):
        got = boards.get(idx, "<missing>")
        exp = EXPECTED[idx]
        ok = (got == exp)
        if not ok:
            all_ok = False
        print(f"{'PASS' if ok else 'FAIL'} Board #{idx}: {got} (expected {exp})")

    if not all_ok:
        return 1
    print("PASS: all 14 boards (Board #0..#13) enumerated with zero n/a slots")
    return 0


if __name__ == "__main__":
    sys.exit(main())
