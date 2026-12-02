#!/usr/bin/env python3
"""Autonomous end-to-end regression suite for ALL 8 X32 FX slots & ALL 61 FX types.

Tests in a single isolated QEMU + dsp-server boot (and optional X32_NO_JIT=1 parity run):
  1. Default FX1..FX5 verification (VRM, HALL, DLY, CRS send/returns + FX5 AMP insert distortion).
  2. ALL 16 insert channels (FX1L..FX8R) with GEQ (-15 dB cut) -> >= 12 dB attenuation each.
  3. ALL 61 FX1..FX4 algorithms (0..60) in parallel batches of 4:
     - zero unsupported SHARC instructions
     - active finite non-DC-pinned audio
     - non-zero SDRAM tails for reverbs/delays & stereo L-R width for stereo FX
     - live LCG PRNG / LFO modulation check (period-to-period residual)
  4. ALL 34 FX5..FX8 insert-only algorithms (0..33) in insert mode.
  5. JIT vs X32_NO_JIT=1 parity verification across key fixed-point/SDRAM/float FX families.
"""
import argparse
import math
import os
import pathlib
import re
import shutil
import socket
import struct
import subprocess
import sys
import time
import wave

ROOT = pathlib.Path(__file__).resolve().parent.parent
_DEFAULT_QEMU = "/root/qemu/build/qemu-system-arm"
if not pathlib.Path(_DEFAULT_QEMU).exists() and (
        pathlib.Path.home() / "qemu/build/qemu-system-arm").exists():
    _DEFAULT_QEMU = str(pathlib.Path.home() / "qemu/build/qemu-system-arm")
QEMU = os.environ.get("QEMU", _DEFAULT_QEMU)
X32EMU = os.environ.get("X32EMU", str(ROOT / "build" / "x32emu"))
ELF = os.environ.get("ELF", str(ROOT / "run4" / "dcpapp.elf"))
SD_SRC = pathlib.Path(os.environ.get("SD", str(ROOT / "run" / "sd_core.img")))

REVERB_OR_DELAY = {
    "HALL", "AMBI", "RPLT", "ROOM", "CHAM", "PLAT", "VREV", "VRM",
    "GATE", "RVRS", "DLY", "3TAP", "4TAP", "D/RV", "CR/R", "FL/R",
    "D/CR", "D/FL", "MODD",
}
STEREO_WIDTH = {
    "HALL", "AMBI", "RPLT", "ROOM", "CHAM", "PLAT", "VREV", "VRM",
    "CRS", "FLNG", "DIMC", "ROTA", "PAN",
}
MODULATED_FX = {"HALL", "VREV", "CRS"}


def pad4(b: bytes) -> bytes:
    return b + b"\x00" * ((4 - len(b) % 4) % 4)


def make_msg(addr: str, *args) -> bytes:
    tags, body = ",", b""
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


def osc_rw(port: int, addr: str, *args, retries: int = 5, delay: float = 0.02):
    for _ in range(retries):
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.bind(("0.0.0.0", 0))
        s.settimeout(0.8)
        try:
            if args:
                s.sendto(make_msg(addr, *args), ("127.0.0.1", port))
                time.sleep(delay)
            s.sendto(make_msg(addr), ("127.0.0.1", port))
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
                return body.split(b"\x00", 1)[0].decode("ascii", "replace")
            return None
        except Exception:
            pass
        finally:
            s.close()
    return None


def _parse_xp_words(text: str) -> list[int]:
    words = []
    for line in text.splitlines():
        m = re.match(r"^[0-9a-fA-F]{8,16}:\s+(.*)$", line.strip())
        if m:
            for tok in m.group(1).split():
                if tok.lower().startswith("0x"):
                    words.append(int(tok, 16))
    return words


def mon_read_words(mon_port: int, phys_addr: int, count: int) -> list[int]:
    try:
        s = socket.create_connection(("127.0.0.1", mon_port), timeout=1.5)
    except OSError:
        return []
    try:
        s.settimeout(0.15)
        try:
            while True:
                if not s.recv(4096):
                    break
        except (socket.timeout, OSError):
            pass
        s.settimeout(0.8)
        s.sendall(f"xp /{count}wx 0x{phys_addr:08x}\n".encode("ascii"))
        buf = b""
        t0 = time.time()
        while time.time() - t0 < 1.5:
            try:
                chunk = s.recv(4096)
                if not chunk:
                    break
                buf += chunk
                text = buf.decode("ascii", "replace")
                words = _parse_xp_words(text)
                if len(words) >= count and text.rstrip().endswith("(qemu)"):
                    return words
            except (socket.timeout, OSError):
                break
        return _parse_xp_words(buf.decode("ascii", "replace"))
    except Exception:
        return []
    finally:
        s.close()


def get_fx_shadow_base(mon_port: int):
    words = mon_read_words(mon_port, 0x801718F0, 2)
    if len(words) >= 2 and words[1] != 0:
        return words[1]
    return None


def wait_fx_slots_ready(mon_port: int, out_wav: pathlib.Path, fx_slots: list[int],
                        min_wall_s: float, timeout_s: float = 45.0) -> None:
    if min_wall_s > 0.0:
        time.sleep(min_wall_s)
    t0 = time.time()
    base = None
    while time.time() - t0 < timeout_s:
        if base is None:
            base = get_fx_shadow_base(mon_port)
        if base is not None:
            gains = mon_read_words(mon_port, base + 57 * 4, 34)
            algos = mon_read_words(mon_port, base + 4957 * 4, 8)
            if len(gains) >= 32 and len(algos) >= 8:
                ready = True
                for fxn in fx_slots:
                    dsp_slot = (fxn + 3) % 8
                    if (algos[dsp_slot] == 0
                            or gains[dsp_slot * 4 + 2] != 0x3F800000
                            or gains[dsp_slot * 4 + 3] != 0x3F800000):
                        ready = False
                        break
                if ready:
                    wait_settle(out_wav, 9600, 0.2, timeout_s=timeout_s)
                    return
        time.sleep(0.15)
    # Fallback if monitor read failed or timed out
    wait_settle(out_wav, int(min_wall_s * 48000), min_wall_s * 2.5, timeout_s=timeout_s)


def osc_node(port: int, path: str) -> str:
    for _ in range(5):
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.bind(("0.0.0.0", 0))
        s.settimeout(0.8)
        try:
            s.sendto(make_msg("/node", path), ("127.0.0.1", port))
            data, _ = s.recvfrom(4096)
            end = data.index(b"\x00")
            rest = data[(end + 4) & ~3:]
            te = rest.index(b"\x00")
            body = rest[(te + 4) & ~3:]
            return body.split(b"\x00", 1)[0].decode("ascii", "replace").strip()
        except Exception:
            pass
        finally:
            s.close()
    return ""


def read_stats(path: pathlib.Path) -> dict:
    out = {}
    if path.exists():
        for line in path.read_text().splitlines():
            if "=" in line:
                k, v = line.split("=", 1)
                out[k.strip()] = v.strip()
    return out


def wav_frames(path: pathlib.Path) -> int:
    if not path.exists():
        return 0
    return max(0, (path.stat().st_size - 44) // 4)


def wait_settle(path: pathlib.Path, min_frames: int, min_wall_s: float,
                timeout_s: float = 40.0) -> None:
    f0 = wav_frames(path)
    t0 = time.time()
    while time.time() - t0 < timeout_s:
        if (wav_frames(path) - f0) >= min_frames and (time.time() - t0) >= min_wall_s:
            return
        time.sleep(0.03)
    raise RuntimeError(
        f"Timeout waiting for {min_frames} frames & {min_wall_s:.2f}s "
        f"(got {wav_frames(path) - f0} frames)")


def read_wav_window(path: pathlib.Path, f0: int, f1: int):
    with open(path, "rb") as f:
        f.seek(44 + f0 * 4)
        raw = f.read((f1 - f0) * 4)
    n = len(raw) // 4
    vals = struct.unpack(f"<{2 * n}h", raw[:n * 4])
    return (
        [vals[2 * i] / 32768.0 for i in range(n)],
        [vals[2 * i + 1] / 32768.0 for i in range(n)],
    )


def capture(wav_path: pathlib.Path, stats_path: pathlib.Path,
            settle_frames: int = 9600, settle_wall_s: float = 0.15,
            window_frames: int = 9600):
    wait_settle(wav_path, settle_frames, settle_wall_s)
    fa = wav_frames(wav_path)
    wait_settle(wav_path, window_frames, 0.0)
    fb = wav_frames(wav_path)
    return read_wav_window(wav_path, fa, fb), read_stats(stats_path)


def rms_dbfs(xs) -> float:
    if not xs:
        return -200.0
    v = math.sqrt(sum(x * x for x in xs) / len(xs))
    return 20.0 * math.log10(v) if v > 1e-10 else -200.0


def goertzel_dbfs(xs, freq: float, sr: int = 48000) -> float:
    if not xs:
        return -200.0
    n = min(len(xs), 4800)
    w = 2.0 * math.pi * freq / sr
    step_re, step_im = math.cos(w), -math.sin(w)
    re, im, cr, ci = 0.0, 0.0, 1.0, 0.0
    for i in range(n):
        x = xs[i]
        re += x * cr
        im += x * ci
        cr, ci = cr * step_re - ci * step_im, cr * step_im + ci * step_re
    mag = 2.0 * math.hypot(re, im) / n
    return 20.0 * math.log10(mag) if mag > 1e-10 else -200.0


def make_mono_chord_wav(path: pathlib.Path) -> None:
    # 192 samples = exact common integer period of 250 Hz, 1000 Hz, 3500 Hz @ 48 kHz.
    # 750 Hz is absent from dry input so harmonic distortion is cleanly observable.
    sr = 48000
    secs = 4
    freqs = [(250.0, 0.12), (1000.0, 0.12), (3500.0, 0.10)]
    buf = bytearray()
    for i in range(sr * secs):
        t = i / sr
        s = sum(a * math.sin(2.0 * math.pi * f * t) for f, a in freqs)
        buf += struct.pack("<h", max(-32767, min(32767, int(round(s * 32767.0)))))
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(sr)
        w.writeframes(buf)


def analyze_pair(ls, rs):
    db_l, db_r = rms_dbfs(ls), rms_dbfs(rs)
    pk_l = max((abs(x) for x in ls), default=0.0)
    pk_r = max((abs(x) for x in rs), default=0.0)
    dc_l = sum(ls) / len(ls) if ls else 0.0
    dc_r = sum(rs) / len(rs) if rs else 0.0
    diff_lr = rms_dbfs([a - b for a, b in zip(ls, rs)])
    mod_res = -200.0
    if len(ls) >= 9600:
        mod_res = rms_dbfs([b - a for a, b in zip(ls[:4800], ls[4800:9600])])
    return {
        "db_l": db_l, "db_r": db_r,
        "pk_l": pk_l, "pk_r": pk_r,
        "dc": max(abs(dc_l), abs(dc_r)),
        "diff_lr": diff_lr,
        "mod_res": mod_res,
    }


def stereo_rms_dbfs(info: dict) -> float:
    return 10.0 * math.log10(0.5 * (10.0 ** (info["db_l"] / 10.0) + 10.0 ** (info["db_r"] / 10.0)))


def setup_clean_console(port: int) -> None:
    osc_rw(port, "/main/st/mix/on", 1)
    osc_rw(port, "/main/st/mix/fader", 0.75)
    osc_rw(port, "/main/st/mix/pan", 0.5)
    for ch in range(2, 33):
        osc_rw(port, f"/ch/{ch:02d}/mix/on", 0)
    osc_rw(port, "/ch/01/mix/on", 1)
    osc_rw(port, "/ch/01/mix/fader", 0.75)
    osc_rw(port, "/ch/01/mix/pan", 0.5)
    osc_rw(port, "/ch/01/mix/st", 1)
    osc_rw(port, "/ch/01/eq/on", 0)
    osc_rw(port, "/ch/01/dyn/on", 0)
    osc_rw(port, "/ch/01/gate/on", 0)
    osc_rw(port, "/ch/01/insert/on", 0)
    osc_rw(port, "/ch/01/insert/pos", 1)
    for b in range(1, 17):
        osc_rw(port, f"/bus/{b:02d}/mix/st", 0)
        osc_rw(port, f"/bus/{b:02d}/mix/on", 1)
        osc_rw(port, f"/bus/{b:02d}/mix/fader", 0.75)
        osc_rw(port, f"/ch/01/mix/{b:02d}/on", 0)
        osc_rw(port, f"/ch/01/mix/{b:02d}/level", 0.0)
    osc_rw(port, "/ch/01/mix/13/pan", 0.5)
    osc_rw(port, "/ch/01/mix/15/pan", 0.5)
    for fxn, busn in [(1, 13), (2, 14), (3, 15), (4, 16)]:
        osc_rw(port, f"/fx/{fxn}/source/l", busn)
        osc_rw(port, f"/fx/{fxn}/source/r", busn)
    for fr in range(1, 9):
        osc_rw(port, f"/fxrtn/{fr:02d}/mix/st", 0)
        osc_rw(port, f"/fxrtn/{fr:02d}/mix/on", 1)
        osc_rw(port, f"/fxrtn/{fr:02d}/mix/fader", 0.75)
        osc_rw(port, f"/fxrtn/{fr:02d}/mix/pan", 0.0 if (fr % 2 == 1) else 1.0)


def ensure_canonical_fx1_5(osc_port: int, mon_port: int, out_wav: pathlib.Path,
                            no_jit: bool = False) -> None:
    changed = []
    for fxn, expect_nm, osc_idx in [
        (1, "VRM", 7),
        (2, "HALL", 0),
        (3, "DLY", 10),
        (4, "CRS", 13),
        (5, "AMP", 27),
    ]:
        parts = osc_node(osc_port, f"fx/{fxn}").split()
        cur_nm = parts[1] if len(parts) > 1 else ""
        if cur_nm != expect_nm:
            osc_rw(osc_port, f"/fx/{fxn}/type", osc_idx)
            changed.append(fxn)
    if changed:
        wait_fx_slots_ready(
            mon_port, out_wav, changed,
            min_wall_s=3.5 if no_jit else 2.2,
            timeout_s=90.0 if no_jit else 45.0,
        )
        if 5 in changed:
            osc_rw(osc_port, "/fx/5/par/01", 1.0)


def boot_stack(work: pathlib.Path, osc_port: int, mon_port: int, no_jit: bool = False):
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True, exist_ok=True)
    sd_copy = work / "sd_core.img"
    shutil.copy2(SD_SRC, sd_copy)
    in_wav = work / "in.wav"
    out_wav = work / "out.wav"
    make_mono_chord_wav(in_wav)
    dsp_sock = work / "dsp.sock"
    serial = work / "serial.log"
    stats = work / "stats.txt"

    env = dict(os.environ, X32_DSP_SOCK=str(dsp_sock))
    if no_jit:
        env["X32_NO_JIT"] = "1"
    else:
        env.pop("X32_NO_JIT", None)

    srv = subprocess.Popen(
        [X32EMU, "dsp-server", "--sock", str(dsp_sock),
         "--wav-in", str(in_wav), "--wav-out", str(out_wav),
         "--audio-out", "none", "--stats", str(stats)],
        env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
    q = None
    try:
        t0 = time.time()
        while not dsp_sock.exists() and time.time() - t0 < 8.0:
            time.sleep(0.05)
        if not dsp_sock.exists():
            raise RuntimeError("dsp.sock did not appear")

        q = subprocess.Popen(
            [QEMU, "-M", "imx25-pdk", "-kernel", ELF, "-display", "none",
             "-monitor", f"tcp:127.0.0.1:{mon_port},server,nowait",
             "-serial", "file:" + str(serial),
             "-nic", f"user,hostfwd=udp::{osc_port}-:10023",
             "-drive", f"if=sd,index=0,format=raw,file={sd_copy}", "-no-reboot"],
            env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )

        boot_timeout = 150.0 if no_jit else 90.0
        t0 = time.time()
        booted = False
        while time.time() - t0 < boot_timeout:
            if serial.exists() and "Board #13: EVALUATION" in serial.read_text(errors="replace"):
                booted = True
                break
            time.sleep(0.25)
        if not booted:
            raise RuntimeError("QEMU failed to boot")

        t0 = time.time()
        while time.time() - t0 < boot_timeout:
            st = read_stats(stats)
            if (st.get("mix_booted") == "1" and st.get("fx_booted") == "1"
                    and wav_frames(out_wav) >= 60000):
                break
            time.sleep(0.2)
        setup_clean_console(osc_port)
        wait_fx_slots_ready(
            mon_port, out_wav, [1, 2, 3, 4, 5, 6, 7, 8],
            min_wall_s=0.5, timeout_s=60.0 if no_jit else 30.0)
        return srv, q, out_wav, stats
    except Exception:
        if q is not None:
            q.terminate()
            q.wait(timeout=3)
        srv.terminate()
        srv.wait(timeout=3)
        raise


def stop_stack(srv, q):
    for proc in (q, srv):
        if proc is not None:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=3)


def run_parity_suite(osc_port: int, mon_port: int, jit_ref: dict) -> int:
    work = pathlib.Path("/tmp/x32-fx-all-nojit")
    print("\n=== TEST 5: JIT vs X32_NO_JIT=1 PARITY CHECK ===", flush=True)
    srv, q, out_wav, stats = boot_stack(work, osc_port, mon_port, no_jit=True)
    failures = 0
    try:
        (ld, rd), _ = capture(out_wav, stats, settle_frames=9600, settle_wall_s=0.2)
        dry_db = rms_dbfs(ld)
        print(f"  NO_JIT CH1 DRY: L={dry_db:.2f} dBFS (JIT={jit_ref['dry_db']:.2f})", flush=True)

        # Default FX1..4 (VRM, HALL, DLY, CRS) + AMP (FX5L)
        ensure_canonical_fx1_5(osc_port, mon_port, out_wav, no_jit=True)
        osc_rw(osc_port, "/ch/01/mix/st", 0)
        for fxn, busn in [(1, 13), (2, 14), (3, 15), (4, 16)]:
            r1, r2 = 2 * fxn - 1, 2 * fxn
            osc_rw(osc_port, f"/fxrtn/{r1:02d}/mix/st", 1)
            osc_rw(osc_port, f"/fxrtn/{r2:02d}/mix/st", 1)
            osc_rw(osc_port, f"/ch/01/mix/{busn:02d}/on", 1)
            osc_rw(osc_port, f"/ch/01/mix/{busn:02d}/level", 0.75)
            (lw, rw), st = capture(out_wav, stats, settle_frames=14400, settle_wall_s=0.25, window_frames=14400)
            osc_rw(osc_port, f"/ch/01/mix/{busn:02d}/on", 0)
            (lt, _), _ = capture(out_wav, stats, settle_frames=960, settle_wall_s=0.03, window_frames=4800)
            osc_rw(osc_port, f"/fxrtn/{r1:02d}/mix/st", 0)
            osc_rw(osc_port, f"/fxrtn/{r2:02d}/mix/st", 0)
            nm = osc_node(osc_port, f"fx/{fxn}").split()[1]
            info = analyze_pair(lw, rw)
            tail_db = rms_dbfs(lt)
            ref = jit_ref[f"def_{nm}"]
            st_db = stereo_rms_dbfs(info)
            ref_st_db = stereo_rms_dbfs(ref)
            delta = abs(st_db - ref_st_db)
            tol = 2.0 if nm == "HALL" else 1.5
            ok = (delta <= tol and st.get("fx_unsupported") == "0"
                  and max(info["db_l"], info["db_r"]) > -35.0 and tail_db > -70.0)
            if not ok:
                failures += 1
            print(f"  {'PASS' if ok else 'FAIL'} {nm:4s} (FX{fxn}): NO_JIT ST={st_db:6.2f} "
                  f"JIT={ref_st_db:6.2f} diff={delta:4.2f}dB L-R={info['diff_lr']:6.2f} tail={tail_db:6.2f}",
                  flush=True)

        # FX5L AMP distortion
        osc_rw(osc_port, "/ch/01/mix/st", 1)
        osc_rw(osc_port, "/ch/01/insert/sel", "FX5L")
        osc_rw(osc_port, "/ch/01/insert/on", 1)
        wait_settle(out_wav, 48000, 1.6, timeout_s=60.0)
        (la, _), st = capture(out_wav, stats, settle_frames=4800, settle_wall_s=0.1, window_frames=6400)
        g750 = goertzel_dbfs(la, 750.0)
        ref_amp = jit_ref["def_AMP_750"]
        delta_amp = abs(g750 - ref_amp)
        ok_amp = delta_amp <= 1.5 and g750 > -45.0
        if not ok_amp:
            failures += 1
        print(f"  {'PASS' if ok_amp else 'FAIL'} AMP  (FX5L): NO_JIT 750Hz={g750:6.2f} JIT={ref_amp:6.2f} diff={delta_amp:4.2f}dB", flush=True)
        osc_rw(osc_port, "/ch/01/insert/on", 0)
        wait_settle(out_wav, 14400, 0.4, timeout_s=60.0)

        # WAVD (37 -> LOGB+SSFR) & ROTA (18 -> ASHIFT+SSFR)
        osc_rw(osc_port, "/ch/01/mix/st", 0)
        osc_rw(osc_port, "/fx/1/type", 37)  # WAVD
        osc_rw(osc_port, "/fx/2/type", 18)  # ROTA
        wait_fx_slots_ready(mon_port, out_wav, [1, 2], min_wall_s=3.5, timeout_s=90.0)
        for fxn, busn, key in [(1, 13, "WAVD"), (2, 14, "ROTA")]:
            r1, r2 = 2 * fxn - 1, 2 * fxn
            osc_rw(osc_port, f"/fxrtn/{r1:02d}/mix/st", 1)
            osc_rw(osc_port, f"/fxrtn/{r2:02d}/mix/st", 1)
            osc_rw(osc_port, f"/ch/01/mix/{busn:02d}/on", 1)
            osc_rw(osc_port, f"/ch/01/mix/{busn:02d}/level", 0.75)
            (lw, rw), st = capture(out_wav, stats, settle_frames=14400, settle_wall_s=0.25, window_frames=9600)
            osc_rw(osc_port, f"/ch/01/mix/{busn:02d}/on", 0)
            osc_rw(osc_port, f"/fxrtn/{r1:02d}/mix/st", 0)
            osc_rw(osc_port, f"/fxrtn/{r2:02d}/mix/st", 0)
            info = analyze_pair(lw, rw)
            ref = jit_ref[key]
            if key == "ROTA":
                st_db = stereo_rms_dbfs(info)
                ref_st_db = stereo_rms_dbfs(ref)
                delta = abs(st_db - ref_st_db)
                ok = (delta <= 2.5 and st.get("fx_unsupported") == "0"
                      and st_db > -55.0 and info["diff_lr"] > -35.0)
                detail = f"NO_JIT ST={st_db:6.2f} JIT={ref_st_db:6.2f}"
            else:
                delta = abs(info["db_l"] - ref["db_l"])
                ok = delta <= 1.5 and st.get("fx_unsupported") == "0" and info["db_l"] > -55.0
                detail = f"NO_JIT L={info['db_l']:6.2f} JIT={ref['db_l']:6.2f}"
            if not ok:
                failures += 1
            print(f"  {'PASS' if ok else 'FAIL'} {key:4s} (FX{fxn}): {detail} "
                  f"diff={delta:4.2f}dB L-R={info['diff_lr']:6.2f}",
                  flush=True)
        return failures
    finally:
        stop_stack(srv, q)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--skip-parity", action="store_true")
    ap.add_argument("--osc-port", type=int, default=int(os.environ.get("OSC_PORT", "10055")))
    ap.add_argument("--mon-port", type=int, default=int(os.environ.get("MON_PORT", "4635")))
    args = ap.parse_args()

    work = pathlib.Path("/tmp/x32-fx-all-regress")
    jit_ref = {}
    failures = 0

    srv, q, out_wav, stats = boot_stack(work, args.osc_port, args.mon_port, no_jit=False)
    try:
        (ld, rd), st0 = capture(out_wav, stats, settle_frames=9600, settle_wall_s=0.2, window_frames=9600)
        dry_db = rms_dbfs(ld)
        dry_750 = goertzel_dbfs(ld, 750.0)
        jit_ref["dry_db"] = dry_db
        print(f"CH1 DRY: L={dry_db:.2f} dBFS R={rms_dbfs(rd):.2f} dBFS 750Hz={dry_750:.2f} dBFS", flush=True)
        if dry_db < -25.0 or dry_750 > -85.0:
            print("FAIL Baseline dry CH1 signal invalid!", flush=True)
            failures += 1

        # ------------------------------------------------------------------
        print("\n=== TEST 1: DEFAULT FX1..FX5 END-TO-END ===", flush=True)
        ensure_canonical_fx1_5(args.osc_port, args.mon_port, out_wav, no_jit=False)
        osc_rw(args.osc_port, "/ch/01/mix/st", 0)
        for fxn, busn in [(1, 13), (2, 14), (3, 15), (4, 16)]:
            r1, r2 = 2 * fxn - 1, 2 * fxn
            osc_rw(args.osc_port, f"/fxrtn/{r1:02d}/mix/st", 1)
            osc_rw(args.osc_port, f"/fxrtn/{r2:02d}/mix/st", 1)
            osc_rw(args.osc_port, f"/ch/01/mix/{busn:02d}/on", 1)
            osc_rw(args.osc_port, f"/ch/01/mix/{busn:02d}/level", 0.75)
            (lw, rw), st = capture(out_wav, stats, settle_frames=14400, settle_wall_s=0.25, window_frames=14400)
            osc_rw(args.osc_port, f"/ch/01/mix/{busn:02d}/on", 0)
            (lt, _), _ = capture(out_wav, stats, settle_frames=960, settle_wall_s=0.03, window_frames=4800)
            osc_rw(args.osc_port, f"/fxrtn/{r1:02d}/mix/st", 0)
            osc_rw(args.osc_port, f"/fxrtn/{r2:02d}/mix/st", 0)

            nm = osc_node(args.osc_port, f"fx/{fxn}").split()[1]
            info = analyze_pair(lw, rw)
            tail_db = rms_dbfs(lt)
            jit_ref[f"def_{nm}"] = info
            ok = (max(info["db_l"], info["db_r"]) > -35.0
                  and st.get("fx_unsupported") == "0")
            if nm in {"VRM", "HALL", "CRS"}:
                ok = ok and info["diff_lr"] > -35.0
            if nm in {"VRM", "HALL"}:
                ok = ok and tail_db > -60.0
            if nm == "DLY":
                ok = ok and tail_db > -55.0
            if not ok:
                failures += 1
            print(f"  {'PASS' if ok else 'FAIL'} Default FX{fxn} ({nm:4s}): "
                  f"L={info['db_l']:6.2f} R={info['db_r']:6.2f} L-R={info['diff_lr']:6.2f} "
                  f"tail={tail_db:6.2f} mod={info['mod_res']:6.2f}", flush=True)

        osc_rw(args.osc_port, "/ch/01/mix/st", 1)
        osc_rw(args.osc_port, "/ch/01/insert/sel", "FX5L")
        osc_rw(args.osc_port, "/ch/01/insert/on", 1)
        wait_settle(out_wav, 48000, 1.6, timeout_s=60.0)
        (la, _), st = capture(out_wav, stats, settle_frames=4800, settle_wall_s=0.1, window_frames=6400)
        g750 = goertzel_dbfs(la, 750.0)
        jit_ref["def_AMP_750"] = g750
        ok_amp = g750 > -45.0 and (g750 - dry_750) > 40.0
        if not ok_amp:
            failures += 1
        print(f"  {'PASS' if ok_amp else 'FAIL'} Default FX5L (AMP): L={rms_dbfs(la):6.2f} 750Hz={g750:6.2f} (dry={dry_750:.2f})", flush=True)
        osc_rw(args.osc_port, "/ch/01/insert/on", 0)
        wait_settle(out_wav, 14400, 0.4)

        # ------------------------------------------------------------------
        print("\n=== TEST 2: ALL 16 INSERT CHANNELS (FX1L..FX8R) WITH GEQ -15 dB ===", flush=True)
        for fxn in range(1, 9):
            if fxn <= 4:
                osc_rw(args.osc_port, f"/fx/{fxn}/source/l", 0, delay=0.015)
                osc_rw(args.osc_port, f"/fx/{fxn}/source/r", 0, delay=0.015)
            osc_rw(args.osc_port, f"/fx/{fxn}/type", "GEQ", delay=0.015)
        wait_fx_slots_ready(args.mon_port, out_wav, list(range(1, 9)), min_wall_s=2.2)
        for fxn in range(1, 9):
            for p in range(1, 32):
                osc_rw(args.osc_port, f"/fx/{fxn}/par/{p:02d}", 0.0, delay=0.015)  # -15.0 dB
        wait_settle(out_wav, 14400, 0.35)

        for fxn in range(1, 9):
            for side in ("L", "R"):
                sel = f"FX{fxn}{side}"
                osc_rw(args.osc_port, "/ch/01/insert/on", 0)
                wait_settle(out_wav, 14400, 0.4)
                osc_rw(args.osc_port, "/ch/01/insert/sel", sel)
                osc_rw(args.osc_port, "/ch/01/insert/on", 1)
                wait_settle(out_wav, 48000, 1.6, timeout_s=60.0)
                (li, _), st = capture(out_wav, stats, settle_frames=4800, settle_wall_s=0.1, window_frames=4800)
                db = rms_dbfs(li)
                drop = dry_db - db
                ok = drop >= 12.0 and st.get("fx_unsupported") == "0"
                if not ok:
                    failures += 1
                print(f"  {'PASS' if ok else 'FAIL'} Insert {sel:4s}: L={db:6.2f} dBFS (drop={drop:+5.2f} dB)", flush=True)
        osc_rw(args.osc_port, "/ch/01/insert/on", 0)
        wait_settle(out_wav, 14400, 0.4)

        # ------------------------------------------------------------------
        print("\n=== TEST 3: ALL 61 FX TYPES (0..60) ON FX1..FX4 (BATCHES OF 4) ===", flush=True)
        osc_rw(args.osc_port, "/ch/01/mix/st", 0)
        for fxn, busn in [(1, 13), (2, 14), (3, 15), (4, 16)]:
            osc_rw(args.osc_port, f"/fx/{fxn}/source/l", busn)
            osc_rw(args.osc_port, f"/fx/{fxn}/source/r", busn)

        for batch_start in range(0, 61, 4):
            batch = list(range(batch_start, min(61, batch_start + 4)))
            for k, osc_idx in enumerate(batch):
                osc_rw(args.osc_port, f"/fx/{k + 1}/type", osc_idx)
            wait_fx_slots_ready(
                args.mon_port, out_wav, [k + 1 for k in range(len(batch))], min_wall_s=2.2)

            for k, osc_idx in enumerate(batch):
                fxn = k + 1
                busn = 12 + fxn
                r1, r2 = 2 * fxn - 1, 2 * fxn
                nh = osc_node(args.osc_port, f"fx/{fxn}")
                fx_name = nh.split()[1] if len(nh.split()) > 1 else f"#{osc_idx}"

                osc_rw(args.osc_port, f"/fxrtn/{r1:02d}/mix/st", 1)
                osc_rw(args.osc_port, f"/fxrtn/{r2:02d}/mix/st", 1)
                osc_rw(args.osc_port, f"/ch/01/mix/{busn:02d}/on", 1)
                osc_rw(args.osc_port, f"/ch/01/mix/{busn:02d}/level", 0.75)

                (lon, ron), st = capture(out_wav, stats, settle_frames=12000, settle_wall_s=0.2, window_frames=9600)
                info = analyze_pair(lon, ron)
                if fx_name in {"WAVD", "ROTA"}:
                    jit_ref[fx_name] = info

                osc_rw(args.osc_port, f"/ch/01/mix/{busn:02d}/on", 0)
                (lt, rt), _ = capture(out_wav, stats, settle_frames=960, settle_wall_s=0.02, window_frames=4800)
                tail_db = max(rms_dbfs(lt), rms_dbfs(rt))

                osc_rw(args.osc_port, f"/fxrtn/{r1:02d}/mix/st", 0)
                osc_rw(args.osc_port, f"/fxrtn/{r2:02d}/mix/st", 0)

                reasons = []
                if st.get("fx_unsupported", "0") != "0" or st.get("mix_unsupported", "0") != "0":
                    reasons.append("UNSUP")
                if max(info["db_l"], info["db_r"]) < -55.0:
                    reasons.append("SILENT")
                if info["dc"] > 0.05:
                    reasons.append(f"DC={info['dc']:.3f}")
                if info["pk_l"] >= 0.9995 and info["db_l"] > -1.0:
                    reasons.append("RAILING")
                if fx_name in REVERB_OR_DELAY and tail_db < -70.0:
                    reasons.append(f"DEAD_TAIL({tail_db:.1f})")
                if fx_name in STEREO_WIDTH and info["diff_lr"] < -45.0:
                    reasons.append(f"MONO({info['diff_lr']:.1f})")
                if fx_name in MODULATED_FX and info["mod_res"] < -65.0:
                    reasons.append(f"FROZEN_MOD({info['mod_res']:.1f})")

                ok = len(reasons) == 0
                if not ok:
                    failures += 1
                status = "PASS" if ok else "FAIL"
                print(f"  {status} [{osc_idx:2d}] {fx_name:5s} (FX{fxn}): L={info['db_l']:6.1f} R={info['db_r']:6.1f} "
                      f"L-R={info['diff_lr']:6.1f} tail={tail_db:6.1f} mod={info['mod_res']:6.1f} "
                      f"pk=({info['pk_l']:.2f},{info['pk_r']:.2f}) {' '.join(reasons)}", flush=True)

        # ------------------------------------------------------------------
        print("\n=== TEST 4: ALL 34 FX5..FX8 INSERT TYPES (0..33) ===", flush=True)
        osc_rw(args.osc_port, "/ch/01/mix/st", 1)
        for batch_start in range(0, 34, 4):
            batch = list(range(batch_start, min(34, batch_start + 4)))
            for k, osc_idx in enumerate(batch):
                osc_rw(args.osc_port, f"/fx/{k + 5}/type", osc_idx)
            wait_fx_slots_ready(
                args.mon_port, out_wav, [k + 5 for k in range(len(batch))], min_wall_s=1.0)

            for k, osc_idx in enumerate(batch):
                fxn = k + 5
                nh = osc_node(args.osc_port, f"fx/{fxn}")
                fx_name = nh.split()[1] if len(nh.split()) > 1 else f"#{osc_idx}"
                osc_rw(args.osc_port, "/ch/01/insert/sel", f"FX{fxn}L")
                osc_rw(args.osc_port, "/ch/01/insert/on", 1)
                wait_settle(out_wav, 48000, 1.6, timeout_s=60.0)
                (li, ri), st = capture(out_wav, stats, settle_frames=4800, settle_wall_s=0.1, window_frames=4800)
                info = analyze_pair(li, ri)
                osc_rw(args.osc_port, "/ch/01/insert/on", 0)
                wait_settle(out_wav, 14400, 0.4)

                reasons = []
                if st.get("fx_unsupported", "0") != "0" or st.get("mix_unsupported", "0") != "0":
                    reasons.append("UNSUP")
                if info["db_l"] < -55.0:
                    reasons.append("SILENT")
                if info["dc"] > 0.05:
                    reasons.append(f"DC={info['dc']:.3f}")
                ok = len(reasons) == 0
                if not ok:
                    failures += 1
                print(f"  {'PASS' if ok else 'FAIL'} [ins {osc_idx:2d}] {fx_name:5s} (FX{fxn}L): "
                      f"L={info['db_l']:6.1f} (d={info['db_l']-dry_db:+5.1f}) pk={info['pk_l']:.2f} {' '.join(reasons)}",
                      flush=True)

        st_end = read_stats(stats)
        print(f"\nJIT stats: frames={st_end.get('frames')} mix_unsup={st_end.get('mix_unsupported')} "
              f"fx_unsup={st_end.get('fx_unsupported')}", flush=True)
    finally:
        stop_stack(srv, q)

    if not args.skip_parity:
        failures += run_parity_suite(args.osc_port + 1, args.mon_port + 1, jit_ref)

    print(f"\nfx_all_regress: {'PASS' if failures == 0 else f'FAIL ({failures} failures)'}", flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
