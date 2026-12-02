#!/usr/bin/env python3
"""Regression: the patched QEMU x32-dsp device answers runtime FIQ READ frames.

The X32 ARM streams FIQ frames over CSPI1: FEDCBA98, HDR (bit30 = write),
COUNT, payload/dummies.  This device tracks those frames and prepares the SPI
reply word one transaction ahead, like a real SHARC.  By default replies are
zero (faithful transport stub); the opt-in bring-up switch
X32_DSP_REPLY_HEX=<hex> feeds a chosen word to READ frames so the ARM DSP-read
path can be exercised.  X32_DSP_DEBUG=1 logs each reply with -d guest_errors.

This regression boots the real firmware twice and checks:
  * baseline: read frames are tracked, all replies are 0x00000000
  * switched: read frames are tracked, replies are the configured word

Meter OSC streams are still silent (documented in EMULATION_STATUS.md).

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
WORK = pathlib.Path(os.environ.get("WORK", "/tmp/x32-dsp-reply-regress"))
MON = int(os.environ.get("MON_PORT", "4603"))
SECS = int(os.environ.get("SECS", "45"))
PAT = re.compile(r"X32DSP read frame addr=([0-9a-f]+) count=(\d+) reply=([0-9a-f]{8})")


def boot(tag, reply_hex=None, reply_file=None):
    serial = WORK / (tag + ".serial")
    log = WORK / (tag + ".qemu.log")
    serial.unlink(missing_ok=True)
    log.unlink(missing_ok=True)
    env = dict(os.environ, X32_DSP_DEBUG="1")
    env.pop("X32_DSP_REPLY_HEX", None)
    env.pop("X32_DSP_REPLY_FILE", None)
    if reply_hex:
        env["X32_DSP_REPLY_HEX"] = reply_hex
    if reply_file:
        env["X32_DSP_REPLY_FILE"] = str(reply_file)
    cmd = [QEMU, "-M", "imx25-pdk", "-kernel", str(ELF), "-display", "none",
           "-monitor", f"tcp:127.0.0.1:{MON},server,nowait",
           "-serial", "file:" + str(serial),
           "-drive", f"if=sd,index=0,format=raw,file={SD}",
           "-d", "guest_errors,unimp", "-D", str(log), "-no-reboot"]
    p = subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    for _ in range(SECS * 2):
        time.sleep(0.5)
        if serial.exists() and "Board #13: EVALUATION" in serial.read_text(
                errors="replace"):
            break
    time.sleep(4)
    p.terminate()
    p.wait(timeout=10)
    return [m.group(3) for m in PAT.finditer(log.read_text(errors="replace"))]


def main():
    WORK.mkdir(parents=True, exist_ok=True)
    base = boot("baseline")
    switched = boot("switched", "3f800000")
    dm_file = WORK / "dsp_dm_replies.txt"
    dm_file.write_text("e1d45 fffff5f5\ne1c65 b2c00000\nc0f62 ffff9c00\nc0f73 3f800000\n")
    addr_mapped = boot("addr_mapped", reply_file=dm_file)
    print("baseline read replies:     %d tracked, distinct=%s"
          % (len(base), sorted(set(base))[:4]))
    print("switched read replies:     %d tracked, distinct=%s"
          % (len(switched), sorted(set(switched))[:4]))
    print("addr-mapped read replies:  %d tracked, distinct=%s"
          % (len(addr_mapped), sorted(set(addr_mapped))))
    ok = (len(base) > 0 and set(base) == {"00000000"}
          and len(switched) > 0 and set(switched) == {"3f800000"}
          and len(addr_mapped) > 0
          and {"fffff5f5", "b2c00000"}.issubset(set(addr_mapped)))
    for cond, name in [
        (len(base) > 0, "runtime FIQ READ frames tracked"),
        (set(base) == {"00000000"}, "default replies remain zero"),
        (len(switched) > 0, "switched replies emitted"),
        (set(switched) == {"3f800000"}, "switched reply word matches config"),
        ({"fffff5f5", "b2c00000"}.issubset(set(addr_mapped)),
         "address-indexed SHARC DM reply table (X32_DSP_REPLY_FILE) served"),
    ]:
        print("%s %s" % ("PASS" if cond else "FAIL", name))
    if not ok:
        return 1
    print("PASS: x32-dsp runtime READ replies implemented")
    return 0


if __name__ == "__main__":
    sys.exit(main())
