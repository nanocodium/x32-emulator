#!/usr/bin/env python3
"""Isolated SD persistence regression (does not kill other QEMU guests).

Boots the real dcpapp.elf twice against the SAME raw SD image, sets and
saves a channel name via OSC in the first boot, then reads it back after a
full reboot.  Uses its own host OSC port and monitor port so it can run
alongside another guest (e.g. the live panel).

Environment overrides:
  QEMU  - patched qemu-system-arm (default /root/qemu/build/qemu-system-arm)
  ELF   - prepared dcpapp.elf      (default <repo>/run4/dcpapp.elf)
  SD    - raw SD image to test     (default <repo>/run/sd_core.img, copied)
  WORK  - scratch directory        (default /tmp/x32-sd-regress)
"""
import os
import pathlib
import shutil
import socket
import struct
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
WORK = pathlib.Path(os.environ.get("WORK", "/tmp/x32-sd-regress"))
OSC_PORT = int(os.environ.get("OSC_PORT", "10024"))
MON_PORT = int(os.environ.get("MON_PORT", "4593"))
NAME = "SDREG"


def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)


def osc(addr, *args, timeout=1.5):
    tags = ","
    body = b""
    for a in args:
        if isinstance(a, str):
            tags += "s"
            body += pad4(a.encode() + b"\x00")
        elif isinstance(a, float):
            tags += "f"
            body += struct.pack(">f", a)
        elif isinstance(a, int):
            tags += "i"
            body += struct.pack(">i", a)
    pkt = pad4(addr.encode() + b"\x00") + pad4(tags.encode() + b"\x00") + body
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("0.0.0.0", 0))
    s.settimeout(timeout)
    try:
        s.sendto(pkt, ("127.0.0.1", OSC_PORT))
        data = s.recvfrom(4096)[0]
    except socket.timeout:
        data = None
    finally:
        s.close()
    return data


def boot(tag):
    serial = WORK / (tag + ".serial")
    log = WORK / (tag + ".qemu.log")
    cmd = [QEMU, "-M", "imx25-pdk", "-kernel", str(WORK / "dcpapp.elf"),
           "-display", "none",
           "-monitor", f"tcp:127.0.0.1:{MON_PORT},server,nowait",
           "-serial", "file:" + str(serial),
           "-nic", f"user,hostfwd=udp::{OSC_PORT}-:10023",
           "-drive", f"if=sd,index=0,format=raw,file={WORK / 'sd.img'}",
           "-d", "guest_errors,unimp", "-D", str(log), "-no-reboot"]
    p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    for _ in range(90):
        time.sleep(1)
        if serial.exists() and "Board #13: EVALUATION" in serial.read_text(
                errors="replace"):
            return p, serial
    p.terminate()
    p.wait(timeout=5)
    raise RuntimeError(f"{tag}: guest did not finish boot; see {serial}")


def decode(data):
    if not data:
        return None
    end = data.find(b"\x00")
    addr = data[:end].decode(errors="replace")
    body = data[(end + 4) & ~3:]
    tags_end = body.find(b"\x00")
    tags = body[:tags_end].decode(errors="replace")
    val = body[(tags_end + 4) & ~3:]
    if "s" in tags:
        return val.split(b"\x00")[0].decode(errors="replace")
    return addr + " " + tags + " " + val.hex()


def main():
    WORK.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(ELF, WORK / "dcpapp.elf")
    shutil.copyfile(SD, WORK / "sd.img")

    print("boot A: set + save channel name", flush=True)
    p, serial = boot("a")
    try:
        osc("/ch/03/config/name", NAME)
        got = decode(osc("/ch/03/config/name"))
        print("  readback before save:", got, flush=True)
        reply = decode(osc("/save", NAME))
        print("  /save reply:", reply, flush=True)
        wait = int(os.environ.get("SAVE_WAIT", "90"))
        print(f"  waiting {wait}s for on-card userfs write", flush=True)
        time.sleep(wait)
    finally:
        p.terminate()
        p.wait(timeout=10)
    time.sleep(2)

    print("boot B: read back after full reboot", flush=True)
    p, serial = boot("b")
    try:
        got = decode(osc("/ch/03/config/name"))
        print("  readback after reboot:", got, flush=True)
        bootline = [l for l in serial.read_text(errors="replace").splitlines()
                    if "fragments allocated" in l]
        print("  userfs allocator:", bootline[0].strip() if bootline else "?",
              flush=True)
    finally:
        p.terminate()
        p.wait(timeout=10)

    if got != NAME:
        print(f"FAIL: expected {NAME!r}, got {got!r}")
        return 1
    print("PASS: SD state survived a full reboot")
    return 0


if __name__ == "__main__":
    sys.exit(main())
