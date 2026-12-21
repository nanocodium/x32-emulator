#!/usr/bin/env python3
"""LCDC regression: modelled frame timing, BOF/EOF status, and 800x480 scanout.

Boots the real firmware with the patched QEMU (X32_LCDC_TRACE=1), then:
  1. checks the guest reaches full boot,
  2. counts modelled LCDC frames and checks LISR carries BOF|EOF,
  3. asks HMP for a screendump and verifies it is a non-blank 800x480 PPM.

Environment overrides: QEMU, ELF, SD, WORK, MON_PORT, SECS.
Does not kill other QEMU guests (uses its own monitor port and no networking).
"""
import os
import pathlib
import re
import socket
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
WORK = pathlib.Path(os.environ.get("WORK", "/tmp/x32-lcdc-regress"))
MON_PORT = int(os.environ.get("MON_PORT", "4594"))
SECS = int(os.environ.get("SECS", "45"))


def hmp(cmd, port, timeout=3):
    c = socket.create_connection(("127.0.0.1", port), timeout=timeout)
    c.settimeout(timeout)
    time.sleep(0.2)
    try:
        c.recv(4096)
    except OSError:
        pass
    c.sendall((cmd + "\r\n").encode())
    time.sleep(0.6)
    out = b""
    while True:
        try:
            chunk = c.recv(4096)
            if not chunk:
                break
            out += chunk
        except socket.timeout:
            break
    c.close()
    return out.decode(errors="replace")


def main():
    WORK.mkdir(parents=True, exist_ok=True)
    serial = WORK / "serial.log"
    qlog = WORK / "qemu.log"
    ppm = WORK / "panel.ppm"
    for f in (serial, qlog, ppm):
        f.unlink(missing_ok=True)

    env = dict(os.environ, X32_LCDC_TRACE="1")
    cmd = [QEMU, "-M", "imx25-pdk", "-kernel", str(ELF),
           "-display", "none",
           "-monitor", f"tcp:127.0.0.1:{MON_PORT},server,nowait",
           "-serial", "file:" + str(serial),
           "-drive", f"if=sd,index=0,format=raw,file={SD}",
           "-d", "guest_errors,unimp", "-D", str(qlog), "-no-reboot"]
    print("booting:", " ".join(cmd), flush=True)
    p = subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    try:
        for _ in range(SECS * 2):
            time.sleep(0.5)
            if serial.exists() and "Board #13: EVALUATION" in serial.read_text(
                    errors="replace"):
                break
        else:
            print("FAIL: guest did not boot")
            return 1
        time.sleep(2)  # let several frames land

        # 1. frame timing / status evidence
        log = qlog.read_text(errors="replace")
        frames = re.findall(r"X32LCDC frame (\d+) (?:phase=\d+ )?LISR=([0-9a-f]+) "
                            r"LIER=([0-9a-f]+) irq=(\d)", log)
        print(f"modelled frames: {len(frames)} in ~{SECS}s "
              f"({len(frames)/SECS:.1f} Hz target 60)", flush=True)
        if not frames:
            print("FAIL: no LCDC frame interrupts modelled")
            return 1
        lisr = int(frames[-1][1], 16)
        print(f"final LISR=0x{lisr:02x} (BOF=0x1 EOF=0x2 "
              f"GW_BOF=0x10 GW_EOF=0x20)", flush=True)
        if not (lisr & 3):
            print("FAIL: BOF/EOF status bits missing")
            return 1

        # 2. scanout evidence via HMP screendump
        hmp(f"screendump {ppm}", MON_PORT)
        time.sleep(0.5)
        if not ppm.exists():
            print("FAIL: HMP screendump did not produce a file")
            return 1
        raw = ppm.read_bytes()
        parts = raw.split(b"\n", 3)
        if parts[0] != b"P6":
            print("FAIL: screendump is not P6 PPM")
            return 1
        w, h = map(int, parts[1].split())
        pix = parts[3]
        uniq = len(set(pix[i:i + 3] for i in range(0, len(pix) - 2, 3)))
        print(f"screendump: {w}x{h}, {uniq} distinct colors, "
              f"{len(pix)} bytes", flush=True)
        if (w, h) != (800, 480) or uniq < 4:
            print("FAIL: scanout geometry/blank screen")
            return 1
        print("PASS: LCDC frames + BOF/EOF status + 800x480 scanout",
              flush=True)
        return 0
    finally:
        p.terminate()
        p.wait(timeout=10)


if __name__ == "__main__":
    sys.exit(main())
