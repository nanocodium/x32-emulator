#!/usr/bin/env python3
"""Regression: X32 OSC meter subscription and /meters/* stream.

The firmware's meter command (dispatch name "meters", see BRINGUP_NOTES'
OSC command table) takes a **string** argument naming the meter node:
    /xremote
    /meters "/meters/1"
The console then streams binary OSC blobs (type tag 'b') on /meters/1.
Earlier attempts with integer arguments or /subscribe produced nothing.

Verifies with a live QEMU boot:
  * /xremote registration works
  * /meters subscription yields repeated /meters/1 blob packets
  * blobs are non-trivial (>100 bytes) and carry the expected OSC header

Environment: QEMU, ELF, SD, WORK, OSC_PORT, MON_PORT, SECS.
"""
import os
import pathlib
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
WORK = pathlib.Path(os.environ.get("WORK", "/tmp/x32-osc-meter-regress"))
PORT = int(os.environ.get("OSC_PORT", "10035"))
MON = int(os.environ.get("MON_PORT", "4609"))
SECS = int(os.environ.get("SECS", "45"))


def pad(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)


def make_msg(addr, *args):
    tags, body = ",", b""
    for a in args:
        if isinstance(a, str):
            tags += "s"
            body += pad(a.encode() + b"\0")
        elif isinstance(a, int):
            tags += "i"
            body += struct.pack(">i", a)
    return pad(addr.encode() + b"\0") + pad(tags.encode() + b"\0") + body


def main():
    WORK.mkdir(parents=True, exist_ok=True)
    serial = WORK / "serial.log"
    log = WORK / "qemu.log"
    for f in (serial, log):
        f.unlink(missing_ok=True)
    cmd = [QEMU, "-M", "imx25-pdk", "-kernel", str(ELF), "-display", "none",
           "-monitor", f"tcp:127.0.0.1:{MON},server,nowait",
           "-serial", "file:" + str(serial),
           "-nic", f"user,hostfwd=udp::{PORT}-:10023",
           "-drive", f"if=sd,index=0,format=raw,file={SD}",
           "-d", "guest_errors,unimp", "-D", str(log), "-no-reboot"]
    print("booting:", " ".join(cmd), flush=True)
    p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    try:
        for _ in range(SECS * 2):
            time.sleep(0.5)
            if serial.exists() and "Board #13: EVALUATION" in serial.read_text(
                    errors="replace"):
                break

        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.bind(("0.0.0.0", 0))
        s.settimeout(0.3)
        s.sendto(make_msg("/xremote"), ("127.0.0.1", PORT))
        time.sleep(0.5)
        s.sendto(make_msg("/meters", "/meters/1"), ("127.0.0.1", PORT))

        end = time.time() + 5
        meters = []
        while time.time() < end:
            try:
                d, _ = s.recvfrom(65535)
                if d.startswith(b"/meters/1\0"):
                    meters.append(d)
            except socket.timeout:
                pass
        s.close()
    finally:
        p.terminate()
        p.wait(timeout=10)

    boot = "Board #13: EVALUATION" in serial.read_text(errors="replace")
    print("guest boot complete:", boot)
    print("meter packets in 5s:", len(meters))
    tags = ""
    if meters:
        d = meters[0]
        e = d.find(b"\0")
        tags_at = (e + 4) & ~3
        tags_end = d.find(b"\0", tags_at)
        tags = d[tags_at:tags_end].decode(errors="replace")
        print("first packet: addr=%s tags=%s len=%d"
              % (d[:e].decode(), tags, len(d)))
        print("blob head:", d[(tags_end + 4) & ~3:][:24].hex())
    checks = [
        (boot, "guest boot complete"),
        (len(meters) >= 10, "meter stream >= 10 packets / 5s"),
        (",b" in tags, "meter packet carries OSC blob tag 'b'"),
        (bool(meters) and all(len(m) > 100 for m in meters),
         "meter blobs are non-trivial"),
    ]
    for ok, name in checks:
        print("%s %s" % ("PASS" if ok else "FAIL", name))
    if not all(ok for ok, _ in checks):
        return 1
    print("PASS: OSC meter subscription and /meters/1 stream verified")
    return 0


if __name__ == "__main__":
    sys.exit(main())
