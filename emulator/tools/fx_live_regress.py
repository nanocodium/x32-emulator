#!/usr/bin/env python3
"""Live end-to-end FX1 wet-return regression (Mix -> FX -> Delay-Line DMA -> Mix).

Boots x32emu dsp-server + patched QEMU, mutes CH1->Main LR so dry CH1 is silent,
then enables CH1->Bus 13 (FX1 send) and verifies non-zero FX1 wet return in
Main L/R (SP5B slot 6/7).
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
if not pathlib.Path(_DEFAULT_QEMU).exists() and (
        pathlib.Path.home() / "qemu/build/qemu-system-arm").exists():
    _DEFAULT_QEMU = str(pathlib.Path.home() / "qemu/build/qemu-system-arm")
QEMU = os.environ.get("QEMU", _DEFAULT_QEMU)
X32EMU = os.environ.get("X32EMU", str(ROOT / "build" / "x32emu"))
ELF = os.environ.get("ELF", str(ROOT / "run4" / "dcpapp.elf"))
SD = os.environ.get("SD", str(ROOT / "run" / "sd_core.img"))
WORK = pathlib.Path(os.environ.get("WORK", "/tmp/x32-fx-live-regress"))
OSC_PORT = int(os.environ.get("OSC_PORT", "10051"))
MON_PORT = int(os.environ.get("MON_PORT", "4631"))
BOOT_SECS = int(os.environ.get("SECS", "55"))


def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)


def make_msg(addr, *args):
    tags = ","
    body = b""
    for a in args:
        if isinstance(a, float):
            tags += "f"
            body += struct.pack(">f", a)
        elif isinstance(a, int):
            tags += "i"
            body += struct.pack(">i", a)
        elif isinstance(a, str):
            tags += "s"
            body += pad4(a.encode() + b"\x00")
    return pad4(addr.encode() + b"\x00") + pad4(tags.encode() + b"\x00") + body


def osc_rw(addr, *args):
    for _ in range(3):
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.bind(("0.0.0.0", 0))
        s.settimeout(1.0)
        try:
            if args:
                s.sendto(make_msg(addr, *args), ("127.0.0.1", OSC_PORT))
                time.sleep(0.15)
            s.sendto(make_msg(addr), ("127.0.0.1", OSC_PORT))
            data, _ = s.recvfrom(4096)
            end = data.index(b"\x00")
            rest = data[(end + 4) & ~3:]
            te = rest.index(b"\x00")
            tags = rest[:te].decode()
            body = rest[(te + 4) & ~3:]
            if "f" in tags:
                return struct.unpack(">f", body[:4])[0]
            if "i" in tags:
                return struct.unpack(">i", body[:4])[0]
            return None
        except Exception:
            pass
        finally:
            s.close()
    return None


def read_stats(path):
    out = {}
    if not path.exists():
        return out
    for line in path.read_text().splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            out[k.strip()] = v.strip()
    return out


def main():
    shutil.rmtree(WORK, ignore_errors=True)
    WORK.mkdir(parents=True, exist_ok=True)
    sd_copy = WORK / "sd_core.img"
    shutil.copy2(SD, sd_copy)
    dsp_sock = WORK / "dsp.sock"
    serial = WORK / "serial.log"
    qlog = WORK / "qemu.log"
    stats = WORK / "stats.txt"

    srv = subprocess.Popen(
        [X32EMU, "dsp-server", "--sock", str(dsp_sock),
         "--tone-ch", "1", "--tone-freq", "1000", "--tone-amp", "0.25",
         "--audio-out", "none", "--stats", str(stats)],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
    q = None
    try:
        t0 = time.time()
        while not dsp_sock.exists() and time.time() - t0 < 5.0:
            time.sleep(0.05)
        if not dsp_sock.exists():
            raise RuntimeError("dsp.sock did not appear")

        env = dict(os.environ, X32_DSP_SOCK=str(dsp_sock))
        q = subprocess.Popen(
            [QEMU, "-M", "imx25-pdk", "-kernel", ELF,
             "-display", "none",
             "-monitor", f"tcp:127.0.0.1:{MON_PORT},server,nowait",
             "-serial", "file:" + str(serial),
             "-nic", f"user,hostfwd=udp::{OSC_PORT}-:10023",
             "-drive", f"if=sd,index=0,format=raw,file={sd_copy}",
             "-d", "guest_errors,unimp", "-D", str(qlog), "-no-reboot"],
            env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )

        booted = False
        t0 = time.time()
        while time.time() - t0 < BOOT_SECS:
            if serial.exists() and "Board #13: EVALUATION" in serial.read_text(
                    errors="replace"):
                booted = True
                break
            time.sleep(0.25)
        if not booted:
            raise RuntimeError(f"QEMU failed to boot within {BOOT_SECS}s")

        # Wait for both DSPs to boot + scene restore
        t0 = time.time()
        while time.time() - t0 < 20.0:
            st = read_stats(stats)
            if st.get("mix_booted") == "1" and st.get("fx_booted") == "1":
                break
            time.sleep(0.2)
        time.sleep(1.5)

        # Mute CH1 -> Main LR & all buses 01..16, ensure FX1 return & Bus 13 are up
        osc_rw("/config/routing/IN/1-8", 0)
        osc_rw("/ch/01/mix/on", 1)
        osc_rw("/ch/01/mix/fader", 0.75)
        osc_rw("/ch/01/mix/pan", 0.5)
        osc_rw("/ch/01/insert/on", 0)
        osc_rw("/ch/01/gate/on", 0)
        osc_rw("/ch/01/dyn/on", 0)
        osc_rw("/ch/01/eq/on", 0)
        st_val = osc_rw("/ch/01/mix/st", 0)
        for b in range(1, 17):
            osc_rw(f"/ch/01/mix/{b:02d}/on", 0)
        b13_off = osc_rw("/ch/01/mix/13/on", 0)
        osc_rw("/ch/01/mix/13/pan", 0.5)
        osc_rw("/fx/1/source/l", 13)
        osc_rw("/fx/1/source/r", 13)
        osc_rw("/main/st/mix/on", 1)
        osc_rw("/main/st/mix/fader", 0.75)
        osc_rw("/main/st/mix/pan", 0.5)
        osc_rw("/bus/13/mix/on", 1)
        osc_rw("/bus/13/mix/fader", 0.75)
        for fr in range(1, 9):
            osc_rw(f"/fxrtn/{fr:02d}/mix/on", 1)
            osc_rw(f"/fxrtn/{fr:02d}/mix/st", 1)
            osc_rw(f"/fxrtn/{fr:02d}/mix/fader", 0.75)
        osc_rw("/fxrtn/01/mix/pan", 0.0)
        osc_rw("/fxrtn/02/mix/pan", 1.0)
        time.sleep(1.5)
        w1 = read_stats(stats)
        w1_l = float(w1.get("main_l_dbfs", "-200"))

        # Now send CH1 -> Bus 13 (FX1)
        b13_on = osc_rw("/ch/01/mix/13/on", 1)
        b13_lvl = osc_rw("/ch/01/mix/13/level", 0.75)
        time.sleep(2.5)
        w2 = read_stats(stats)
        w2_l = float(w2.get("main_l_dbfs", "-200"))
        w2_r = float(w2.get("main_r_dbfs", "-200"))

        fr_on = osc_rw("/fxrtn/01/mix/on")
        fr_st = osc_rw("/fxrtn/01/mix/st")
        fr_fdr = osc_rw("/fxrtn/01/mix/fader")
        fx_type = osc_rw("/fx/1/type")
        fx_src_l = osc_rw("/fx/1/source/l")
        fx_src_r = osc_rw("/fx/1/source/r")
        print(f"FX1 wet-return test: st={st_val} b13_off={b13_off} b13_on={b13_on} b13_lvl={b13_lvl} "
              f"fr1=({fr_on},{fr_st},{fr_fdr}) fx1=({fx_type},{fx_src_l},{fx_src_r}) | "
              f"W1(dry-muted)={w1_l:.2f} dBFS (fx0={w1.get('fx0_peak')}), "
              f"W2(FX1-wet) L={w2_l:.2f} dBFS R={w2_r:.2f} dBFS, "
              f"mix_fx={w2.get('mix_fx_mask')} mfx=({w2.get('mfx0_peak')},{w2.get('mfx1_peak')}) "
              f"fx_mix={w2.get('fx_mix_mask')} "
              f"fx0={w2.get('fx0_peak')} fx1={w2.get('fx1_peak')}, "
              f"mix_unsup={w2.get('mix_unsupported')}, fx_unsup={w2.get('fx_unsupported')}")

        checks = [
            ("Both DSPs booted (0000073e)",
             w2.get("mix_verify_reply") == "0000073e" and
             w2.get("fx_verify_reply") == "0000073e"),
            ("Zero unsupported instructions",
             w2.get("mix_unsupported") == "0" and w2.get("fx_unsupported") == "0"),
            ("W1 dry-muted Main L silent (< -60 dBFS)", w1_l < -60.0),
            ("W2 FX1 wet return active (> -45 dBFS & +20 dB over W1)",
             w2_l > -45.0 and (w2_l - w1_l) > 20.0),
        ]
        failed = 0
        for name, ok in checks:
            print(("PASS " if ok else "FAIL ") + name)
            if not ok:
                failed += 1
        return 1 if failed else 0
    finally:
        if q is not None:
            q.terminate()
            try:
                q.wait(timeout=3)
            except subprocess.TimeoutExpired:
                q.kill()
        srv.terminate()
        try:
            srv.wait(timeout=3)
        except subprocess.TimeoutExpired:
            srv.kill()


if __name__ == "__main__":
    sys.exit(main())
