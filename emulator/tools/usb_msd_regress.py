#!/usr/bin/env python3
"""Live i.MX25 ChipIdea USB2 host + FAT32 usb-storage regression.

Boots QEMU (dcpapp.elf) to Board #13, creates a 32 MiB FAT32 virtual USB flash
drive, hot-plugs it onto `usb-bus.1` (`0x53FF4400`, IRQ 35), and asserts:
  1. `USBH: device detected, trying to enumerate`
  2. `USBH: msc device configured`
  3. `Active msd ... 32 MiB`
"""
import os
import pathlib
import shutil
import socket
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
_DEFAULT_QEMU = "/root/qemu/build/qemu-system-arm"
if not pathlib.Path(_DEFAULT_QEMU).exists() and (
        pathlib.Path.home() / "qemu/build/qemu-system-arm").exists():
    _DEFAULT_QEMU = str(pathlib.Path.home() / "qemu/build/qemu-system-arm")
QEMU = os.environ.get("QEMU", _DEFAULT_QEMU)
ELF = os.environ.get("ELF", str(ROOT / "run4" / "dcpapp.elf"))
SD = os.environ.get("SD", str(ROOT / "run" / "sd_core.img"))
WORK = pathlib.Path(os.environ.get("WORK", "/tmp/x32-usb-msd-regress"))
MON_PORT = int(os.environ.get("MON_PORT", "4639"))
SECS = int(os.environ.get("SECS", "50"))


def main():
    shutil.rmtree(WORK, ignore_errors=True)
    WORK.mkdir(parents=True, exist_ok=True)
    usb_img = WORK / "usb.img"
    serial = WORK / "serial.log"
    qlog = WORK / "qemu.log"

    subprocess.check_call(["truncate", "-s", "32M", str(usb_img)])
    subprocess.check_call(
        ["mkfs.vfat", "-F", "32", "-n", "X32USB", str(usb_img)],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )

    q = subprocess.Popen(
        [QEMU, "-M", "imx25-pdk", "-kernel", ELF, "-display", "none",
         "-monitor", f"tcp:127.0.0.1:{MON_PORT},server,nowait",
         "-serial", f"file:{serial}",
         "-drive", f"if=sd,index=0,format=raw,file={SD}", "-snapshot",
         "-drive", f"if=none,id=usbstick,format=raw,file={usb_img}",
         "-d", "guest_errors", "-D", str(qlog), "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
    try:
        t0 = time.time()
        booted = False
        while time.time() - t0 < SECS:
            if serial.exists() and "Board #13: EVALUATION" in serial.read_text(errors="replace"):
                booted = True
                break
            time.sleep(0.25)
        if not booted:
            raise RuntimeError(f"QEMU failed to boot within {SECS}s")
        time.sleep(2.0)

        with socket.create_connection(("127.0.0.1", MON_PORT), timeout=3) as s:
            s.settimeout(1.0)
            s.recv(4096)
            s.sendall(b"device_add usb-storage,id=u1,bus=usb-bus.1,drive=usbstick\n")
            time.sleep(0.3)

        t1 = time.time()
        txt = ""
        while time.time() - t1 < 15.0:
            txt = serial.read_text(errors="replace") if serial.exists() else ""
            if "Active msd" in txt:
                break
            time.sleep(0.25)
    finally:
        q.terminate()
        try:
            q.wait(timeout=5)
        except subprocess.TimeoutExpired:
            q.kill()

    checks = [
        ("USBH: device detected" in txt, "USBH detected hot-plugged device"),
        ("USBH: msc device configured" in txt, "USBH configured MSC class device"),
        ("Active msd" in txt and "32 MiB" in txt, "Active 32 MiB MSD mounted"),
    ]
    for ok, label in checks:
        print(f"{'PASS' if ok else 'FAIL'} {label}")
    if not all(ok for ok, _ in checks):
        print("--- serial.log ---\n" + txt)
        return 1
    print("PASS: i.MX25 ChipIdea USB2 host + FAT32 usb-storage verified end-to-end")
    return 0


if __name__ == "__main__":
    sys.exit(main())
