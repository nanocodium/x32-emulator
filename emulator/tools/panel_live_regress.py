#!/usr/bin/env python3
"""Live end-to-end regression for native macOS virtual console (x32panel).

Boots x32emu dsp-server + patched QEMU with X32_DSP_SOCK, X32_SURFACE_SOCK,
and VNC (:59 -> port 5959), establishes baseline OSC CH1 state (name="KICK",
color=3, fader=0.75, on=1) as x32panel --self-test connects, and verifies:
  1. VNC receives 800x480 non-black GUI frames
  2. UART2 receives motor faders ('F'), LEDs ('L'), meters ('M'), and
     scribble strips ('D') showing "Ch01/KICK"
  3. Physical panel actions (CH1 fader -> ~0.50, CH1 Mute press -> mute ON,
     encoder 1 tick) update both physical Mute LED feedback and live OSC
     (/ch/01/mix/fader, /ch/01/mix/on) inside QEMU.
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
X32PANEL = os.environ.get("X32PANEL", str(ROOT / "build" / "x32panel"))
ELF = os.environ.get("ELF", str(ROOT / "run4" / "dcpapp.elf"))
SD = os.environ.get("SD", str(ROOT / "run" / "sd_core.img"))
WORK = pathlib.Path(os.environ.get("WORK", "/tmp/x32-panel-live-regress"))
VNC_DISP = int(os.environ.get("VNC_DISP", "59"))
VNC_PORT = 5900 + VNC_DISP if VNC_DISP < 100 else VNC_DISP
OSC_PORT = int(os.environ.get("OSC_PORT", "10049"))
MON_PORT = int(os.environ.get("MON_PORT", "4629"))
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
        if "s" in tags:
            return body.split(b"\x00", 1)[0].decode(errors="replace")
        return None
    except Exception:
        return None
    finally:
        s.close()


def main():
    if not pathlib.Path(X32PANEL).exists():
        print(f"SKIP: {X32PANEL} not built (macOS-only native panel)", file=sys.stderr)
        return 1
    shutil.rmtree(WORK, ignore_errors=True)
    WORK.mkdir(parents=True, exist_ok=True)
    dsp_sock = WORK / "dsp.sock"
    surf_sock = WORK / "surface.sock"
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
    panel = None
    try:
        t0 = time.time()
        while not dsp_sock.exists() and time.time() - t0 < 5.0:
            time.sleep(0.05)
        if not dsp_sock.exists():
            raise RuntimeError("dsp.sock did not appear")

        env = dict(os.environ,
                   X32_DSP_SOCK=str(dsp_sock),
                   X32_SURFACE_SOCK=str(surf_sock))
        q = subprocess.Popen(
            [QEMU, "-M", "imx25-pdk", "-kernel", ELF,
             "-vnc", f"127.0.0.1:{VNC_DISP}",
             "-monitor", f"tcp:127.0.0.1:{MON_PORT},server,nowait",
             "-serial", "file:" + str(serial),
             "-nic", f"user,hostfwd=udp::{OSC_PORT}-:10023",
             "-drive", f"if=sd,index=0,format=raw,file={SD}",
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

        # Launch x32panel --self-test now so it connects before we push fresh OSC state.
        panel = subprocess.Popen(
            [X32PANEL, "--self-test",
             "--surface", str(surf_sock),
             "--vnc", f"127.0.0.1:{VNC_PORT}",
             "--timeout", "35"],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        time.sleep(1.2)

        # Trigger fresh 'F', 'L', and 'D' UART2 frames while self-test is listening.
        osc_rw("/ch/01/mix/on", 1)
        osc_rw("/ch/01/mix/fader", 0.25)
        time.sleep(0.25)
        osc_rw("/ch/01/mix/fader", 0.75)
        osc_rw("/ch/01/config/name", "KICK")
        osc_rw("/ch/01/config/color", 3)

        out, err = panel.communicate(timeout=40)
        rc = panel.returncode
        print(out.strip(), flush=True)
        if err.strip():
            print("x32panel stderr:", err.strip(), file=sys.stderr)

        kv = {}
        for line in out.splitlines():
            if "=" in line:
                k, v = line.split("=", 1)
                kv[k.strip()] = v.strip()

        time.sleep(0.3)
        fader_after = osc_rw("/ch/01/mix/fader")
        on_after = osc_rw("/ch/01/mix/on")
        print(f"Post-panel OSC readback: fader={fader_after} on={on_after}", flush=True)

        checks = [
            (rc == 0, f"x32panel --self-test exited 0 (rc={rc})"),
            (kv.get("vnc_size") == "800x480", f"VNC framebuffer 800x480 ({kv.get('vnc_size')})"),
            (int(kv.get("vnc_non_black", "0")) > 5000,
             f"VNC non-black pixels > 5000 ({kv.get('vnc_non_black')})"),
            (int(kv.get("rx_F", "0")) > 0 and int(kv.get("rx_L", "0")) > 0 and
             int(kv.get("rx_M", "0")) > 0 and int(kv.get("rx_D", "0")) > 0,
             "UART2 RX saw F/L/M/D frames"),
            ("KICK" in kv.get("ch1_scribble", ""),
             f"CH1 scribble decoded ({kv.get('ch1_scribble')})"),
            (kv.get("ch1_mute_before") == "0" and kv.get("ch1_mute_after") == "1",
             f"Physical CH1 Mute LED flipped 0->1 ({kv.get('ch1_mute_before')}->{kv.get('ch1_mute_after')})"),
            (fader_after is not None and abs(fader_after - 0.50) < 0.05,
             f"OSC /ch/01/mix/fader updated to ~0.50 ({fader_after})"),
            (on_after == 0, f"OSC /ch/01/mix/on updated to 0 ({on_after})"),
        ]
        for ok, label in checks:
            print(f"{'PASS' if ok else 'FAIL'} {label}")
        if not all(ok for ok, _ in checks):
            return 1
        print("PASS: Live QEMU <-> Dual-SHARC <-> native macOS x32panel verified")
        return 0
    finally:
        for proc in (panel, q, srv):
            if proc is not None and proc.poll() is None:
                proc.terminate()
        for proc in (panel, q, srv):
            if proc is not None:
                try:
                    proc.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    proc.kill()
        shutil.rmtree(WORK, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
