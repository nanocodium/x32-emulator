#!/usr/bin/env python3
"""Live UART3 expansion card regression for ALL 16 X32/M32 cards + empty slot.

Boots the real X32 firmware with each X32_CARD_ID and verifies Board #12 (*8I#,
the real expansion card slot read by get_card_type() at 0x8012e0e8) reports the
exact card string.
"""
import os
import re
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor

QEMU = os.environ.get("X32_QEMU", os.path.expanduser("~/qemu/build/qemu-system-arm"))
ELF = os.environ.get("X32_ELF", "/mnt/data/x32/emulator/run4/dcpapp.elf")
SD = os.environ.get("X32_SD", "/mnt/data/x32/emulator/run/sd_core.img")

ALL_CARDS = [
    ("X-USB:A10",       "x-usb A10"),
    ("X-UF:A1.0",       "x-uf A1.0"),
    ("X-UFW:A1.0",      "x-ufw A1.0"),
    ("X-DANTE:A1.0",    "x-dante A1.0"),
    ("X-ADAT:A1.0",     "x-adat A1.0"),
    ("X-MADI:A1.0",     "x-madi A1.0"),
    ("X-UREC:A1.0",     "x-urec A1.0"),
    ("X-LIVE:A1.0",     "x-live A1.0"),
    ("X-WSG:A1.0",      "x-wsg A1.0"),
    ("DN32-USB:A10",    "dn32-usb A10"),
    ("DN32-DANTE:A1.0", "dn32-dante A1.0"),
    ("DN32-ADAT:A1.0",  "dn32-adat A1.0"),
    ("DN32-MADI:A1.0",  "dn32-madi A1.0"),
    ("DN32-UREC:A1.0",  "dn32-urec A1.0"),
    ("DN32-LIVE:A1.0",  "dn32-live A1.0"),
    ("DN32-WSG:A1.0",   "dn32-wsg A1.0"),
    ("NONE",            "n/a"),
]

def run_one(card_id, expected):
    with tempfile.TemporaryDirectory(prefix="x32-card-") as td:
        slog = os.path.join(td, "serial.log")
        env = dict(os.environ)
        env["X32_CARD_ID"] = card_id
        cmd = [
            QEMU, "-M", "imx25-pdk",
            "-kernel", ELF,
            "-display", "none",
            "-monitor", "none",
            "-serial", f"file:{slog}",
            "-drive", f"if=sd,index=0,format=raw,file={SD}",
            "-snapshot",
            "-no-reboot",
        ]
        p = subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        board6 = None
        deadline = time.time() + 45.0
        try:
            while time.time() < deadline:
                if os.path.exists(slog):
                    txt = open(slog, "r", errors="replace").read()
                    m = re.search(r"Board #12:\s*([^\r\n]+)", txt)
                    if m:
                        board6 = m.group(1).strip()
                        break
                time.sleep(0.25)
        finally:
            p.terminate()
            try:
                p.wait(timeout=3)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()
        ok = (board6 is not None and board6.lower() == expected.lower())
        tag = "PASS" if ok else "FAIL"
        print(f"{tag} {card_id:16s} -> Board #12: {board6!r} (expected {expected!r})", flush=True)
        return ok

def main():
    only = os.environ.get("X32_CARDS", "").strip()
    cards = ALL_CARDS
    if only:
        want = {x.strip().upper() for x in only.split(",") if x.strip()}
        cards = [(cid, exp) for cid, exp in ALL_CARDS if cid.upper() in want or cid.split(":")[0].upper() in want]
    with ThreadPoolExecutor(max_workers=4) as ex:
        results = list(ex.map(lambda item: run_one(*item), cards))
    passed = sum(results)
    print(f"\nSummary: {passed}/{len(results)} expansion card configurations passed", flush=True)
    return 0 if passed == len(results) else 1

if __name__ == "__main__":
    sys.exit(main())
