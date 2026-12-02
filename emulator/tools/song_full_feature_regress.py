#!/usr/bin/env python3
"""Autonomous end-to-end song-audio regression across all X32 console features.

Feeds a real 48 kHz 16-bit PCM WAV song (--song PATH or synthesized multi-band
musical song) into Mix DSP inputs CH1/CH2 via `x32emu dsp-server --wav-in` while
capturing the live Main LR output via `--wav-out` across 11 automated stages:
  1. Boot & Dual-SHARC Health (Board #0..#13, 0000073e, 0 unsupported)
  2. Song Passthrough & Live Meters (/meters/1 CH1/CH2)
  3. UART2 Hardware Fader & Mute
  4. Pan / Stereo Balance
  5. 4-Band PEQ & Low-Cut HPF (DFT spectral verification on song_out.wav)
  6. Dynamics (Compressor & Noise Gate)
  7. Sends, Sends on Fader, BUS SENDS Encoders & MixBus 1 Routing
  8. Effects Rack (FX1..FX4 wet returns via Bus 13..16)
  9. DCA Group & Mute Group (physical M1 button)
 10. Fader Pages & Bank Switching (CH 1-16, CH 17-32, AUX/FX, BUS MSTR, DCA, BUS, MTX/MC)
 11. EQ Screen LCDC Graphic Window Transparency (GWCKEN + GW_PALETTE)
"""
import argparse
import math
import os
import pathlib
import shutil
import socket
import struct
import subprocess
import sys
import time
import wave

ROOT = pathlib.Path(__file__).resolve().parent.parent
_DEFAULT_QEMU = "/root/qemu/build/qemu-system-arm"
if (
    not pathlib.Path(_DEFAULT_QEMU).exists()
    and (pathlib.Path.home() / "qemu/build/qemu-system-arm").exists()
):
    _DEFAULT_QEMU = str(pathlib.Path.home() / "qemu/build/qemu-system-arm")
QEMU = os.environ.get("X32_QEMU", os.environ.get("QEMU", _DEFAULT_QEMU))
X32EMU = os.environ.get("X32EMU", str(ROOT / "build" / "x32emu"))
ELF = os.environ.get("ELF", str(ROOT / "run4" / "dcpapp.elf"))
SD_SRC = os.environ.get("SD", str(ROOT / "run" / "sd_core.img"))
OSC_PORT = int(os.environ.get("OSC_PORT", "10075"))
MON_PORT = int(os.environ.get("MON_PORT", "4675"))


def pad4(b: bytes) -> bytes:
    return b + b"\x00" * ((4 - len(b) % 4) % 4)


def make_msg(addr: str, *args) -> bytes:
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


def osc_rw(addr: str, *args):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("0.0.0.0", 0))
    s.settimeout(1.0)
    try:
        if args:
            s.sendto(make_msg(addr, *args), ("127.0.0.1", OSC_PORT))
            time.sleep(0.10)
        s.sendto(make_msg(addr), ("127.0.0.1", OSC_PORT))
        data, _ = s.recvfrom(4096)
        end = data.index(b"\x00")
        rest = data[(end + 4) & ~3 :]
        te = rest.index(b"\x00")
        tags = rest[:te].decode()
        body = rest[(te + 4) & ~3 :]
        if "f" in tags:
            return struct.unpack(">f", body[:4])[0]
        if "i" in tags:
            return struct.unpack(">i", body[:4])[0]
        return None
    except Exception:
        return None
    finally:
        s.close()


def read_stats(stats_path: pathlib.Path) -> dict[str, str]:
    d: dict[str, str] = {}
    if stats_path.exists():
        for ln in stats_path.read_text(errors="replace").splitlines():
            if "=" in ln:
                k, v = ln.split("=", 1)
                d[k.strip()] = v.strip()
    return d


def encode_uart2_frame(board_id: int, cmd: int, subcmd: int, payload: bytes = b"") -> bytes:
    out = bytearray([0xFE, 0x80 | (board_id & 0x0F)])
    acc = 0xFE - (board_id & 0x0F) - cmd - subcmd - len(payload)
    for b in (cmd, subcmd):
        out.append(b)
        if b == 0xFE:
            out.append(0xFF)
    for b in payload:
        acc -= b
        out.append(b)
        if b == 0xFE:
            out.append(0xFF)
    out.append(0xFE)
    out.append(acc & 0x7F)
    return bytes(out)


class Uart2Parser:
    def __init__(self) -> None:
        self.in_frame = False
        self.esc = False
        self.last_brd = 0xFF
        self.buf = bytearray()

    def feed(self, data: bytes):
        frames = []
        for b in data:
            if b == 0xFE and not self.esc:
                self.esc = True
                continue
            if self.esc:
                self.esc = False
                if b == 0xFF:
                    if self.in_frame:
                        self.buf.append(0xFE)
                elif b & 0x80:
                    self.last_brd = b & 0x0F
                    self.in_frame = True
                    self.buf = bytearray([self.last_brd])
                else:
                    if self.in_frame and len(self.buf) >= 3:
                        frames.append(
                            (self.buf[0], self.buf[1], self.buf[2], bytes(self.buf[3:]))
                        )
                    self.in_frame = False
                    self.buf.clear()
                continue
            if not self.in_frame and self.last_brd <= 0x0F:
                self.in_frame = True
                self.buf = bytearray([self.last_brd, b])
            elif self.in_frame:
                self.buf.append(b)
        return frames


def drain_uart2(s: socket.socket, parser: Uart2Parser, wait_s: float = 0.4):
    s.settimeout(0.05)
    frames = []
    t_end = time.time() + wait_s
    while time.time() < t_end:
        try:
            d = s.recv(16384)
            if not d:
                break
            frames.extend(parser.feed(d))
        except socket.timeout:
            continue
    return frames


def send_btn(s: socket.socket, brd: int, code: int) -> None:
    s.sendall(encode_uart2_frame(brd, ord("b"), 0x80, bytes([0x80 | code])))
    time.sleep(0.05)
    s.sendall(encode_uart2_frame(brd, ord("b"), 0x80, bytes([code])))
    time.sleep(0.05)


def send_fader(s: socket.socket, brd: int, slot: int, adc: int) -> None:
    s.sendall(encode_uart2_frame(brd, ord("b"), 0x80, bytes([0x80 | (0x50 + slot)])))
    time.sleep(0.02)
    s.sendall(encode_uart2_frame(brd, ord("f"), slot, struct.pack("<H", adc)))
    time.sleep(0.05)
    s.sendall(encode_uart2_frame(brd, ord("b"), 0x80, bytes([0x50 + slot])))
    time.sleep(0.05)


def synthesize_song(path: pathlib.Path, seconds: float = 8.0, rate: int = 48000) -> None:
    """Create a multi-band musical stereo WAV (bass/chord/hi-hat) for DSP testing."""
    n = int(seconds * rate)
    pcm = bytearray(n * 4)
    w = 2.0 * math.pi / rate
    for i in range(n):
        # Left (CH1): 80 Hz bass + 440 Hz/660 Hz chord + 5500 Hz overtone
        l_val = (
            0.25 * math.sin(w * 80.0 * i)
            + 0.25 * math.sin(w * 440.0 * i)
            + 0.15 * math.sin(w * 660.0 * i)
            + 0.25 * math.sin(w * 5500.0 * i)
        )
        # Right (CH2): complementary counter-part (165 Hz + 880 Hz + 7000 Hz)
        r_val = (
            0.25 * math.sin(w * 165.0 * i)
            + 0.25 * math.sin(w * 880.0 * i)
            + 0.20 * math.sin(w * 7000.0 * i)
        )
        # Scale to ~-12 dBFS so +15 dB EQ boosts have headroom and Gate thr=0 dB closes cleanly
        l_val *= 0.35
        r_val *= 0.35
        li = max(-32767, min(32767, int(round(l_val * 32767.0))))
        ri = max(-32767, min(32767, int(round(r_val * 32767.0))))
        struct.pack_into("<hh", pcm, i * 4, li, ri)

    with wave.open(str(path), "wb") as wf:
        wf.setnchannels(2)
        wf.setsampwidth(2)
        wf.setframerate(rate)
        wf.writeframes(pcm)


def wav_written_frames(wav_out: pathlib.Path) -> int:
    if not wav_out.exists():
        return 0
    sz = wav_out.stat().st_size
    return max(0, (sz - 44) // 4)


def wait_next_flush(wav_out: pathlib.Path, timeout_s: float = 3.0) -> int:
    f0 = wav_written_frames(wav_out)
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        f1 = wav_written_frames(wav_out)
        if f1 > f0:
            return f1
        time.sleep(0.025)
    return wav_written_frames(wav_out)


def capture_window(wav_out: pathlib.Path, settle_s: float = 0.25, min_frames: int = 12000):
    time.sleep(settle_s)
    f_start = wait_next_flush(wav_out)
    deadline = time.time() + 6.0
    while wav_written_frames(wav_out) - f_start < min_frames and time.time() < deadline:
        time.sleep(0.03)
    f_end = wait_next_flush(wav_out)
    return f_start + 1200, max(f_start + 2400, f_end - 1200)


def read_wav_window(wav_out: pathlib.Path, f_a: int, f_b: int):
    raw = wav_out.read_bytes()
    total = max(0, (len(raw) - 44) // 4)
    a = max(0, min(total, f_a))
    b = max(a, min(total, f_b))
    ls: list[float] = []
    rs: list[float] = []
    for off in range(44 + a * 4, 44 + b * 4, 4):
        li, ri = struct.unpack_from("<hh", raw, off)
        ls.append(li / 32768.0)
        rs.append(ri / 32768.0)
    return ls, rs


def rms_dbfs(samples: list[float]) -> float:
    if not samples:
        return -200.0
    r = math.sqrt(sum(x * x for x in samples) / len(samples))
    return 20.0 * math.log10(r) if r > 1e-10 else -200.0


def goertzel_dbfs(samples: list[float], freq: float, rate: int = 48000) -> float:
    if not samples:
        return -200.0
    n = len(samples)
    w = 2.0 * math.pi * freq / rate
    c = math.cos(w)
    s = math.sin(w)
    re = 0.0
    im = 0.0
    # Direct complex correlation avoids Goertzel accumulation precision drift
    step_re = c
    step_im = -s
    cur_re = 1.0
    cur_im = 0.0
    for x in samples:
        re += x * cur_re
        im += x * cur_im
        nxt_re = cur_re * step_re - cur_im * step_im
        nxt_im = cur_re * step_im + cur_im * step_re
        cur_re, cur_im = nxt_re, nxt_im
    mag = 2.0 * math.hypot(re, im) / n
    return 20.0 * math.log10(mag) if mag > 1e-10 else -200.0


def hmp_cmd(cmd_str: str, timeout: float = 2.5) -> str:
    c = socket.create_connection(("127.0.0.1", MON_PORT), timeout=timeout)
    c.settimeout(timeout)
    time.sleep(0.15)
    try:
        c.recv(4096)
    except OSError:
        pass
    c.sendall((cmd_str + "\r\n").encode())
    time.sleep(0.45)
    out = b""
    while True:
        try:
            chunk = c.recv(8192)
            if not chunk:
                break
            out += chunk
        except socket.timeout:
            break
    c.close()
    return out.decode(errors="replace")


def main() -> int:
    ap = argparse.ArgumentParser(description="Autonomous X32 full-feature song test")
    ap.add_argument("--song", type=pathlib.Path, default=None,
                    help="Optional 48 kHz 16-bit PCM WAV input song")
    ap.add_argument("--work", type=pathlib.Path, default=pathlib.Path("/tmp/x32-song-test"),
                    help="Isolated working directory")
    args = ap.parse_args()

    work: pathlib.Path = args.work
    work.mkdir(parents=True, exist_ok=True)
    sd_copy = work / "sd_copy.img"
    shutil.copy2(SD_SRC, sd_copy)

    song_in = work / "song_in.wav"
    if args.song is not None:
        shutil.copy2(args.song, song_in)
    else:
        synthesize_song(song_in)

    song_out = work / "song_out.wav"
    dsp_sock = work / "dsp.sock"
    surf_sock = work / "surface.sock"
    stats_path = work / "stats.txt"
    serial = work / "serial.log"
    qlog = work / "qemu.log"
    eq_ppm = work / "eq.ppm"
    fb_raw = work / "fb.raw"
    gw_raw = work / "gw.raw"
    pal_raw = work / "pal.raw"
    for f in (song_out, dsp_sock, surf_sock, stats_path, serial, qlog, eq_ppm, fb_raw, gw_raw, pal_raw):
        f.unlink(missing_ok=True)

    dsp = subprocess.Popen(
        [
            str(X32EMU), "dsp-server",
            "--sock", str(dsp_sock),
            "--wav-in", str(song_in),
            "--wav-out", str(song_out),
            "--audio-out", "none",
            "--audio-in", "none",
            "--audio-in-ch", "1",
            "--stats", str(stats_path),
        ],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )

    q = None
    surf = None
    results: list[tuple[str, bool, str]] = []

    def record(name: str, ok: bool, detail: str) -> None:
        results.append((name, ok, detail))
        print(f"{'PASS' if ok else 'FAIL'} [{name}]: {detail}", flush=True)

    try:
        t0 = time.time()
        while not dsp_sock.exists() and time.time() - t0 < 10:
            time.sleep(0.05)
        if not dsp_sock.exists():
            raise RuntimeError("x32emu dsp-server failed to create dsp.sock")

        env = dict(os.environ, X32_DSP_SOCK=str(dsp_sock), X32_SURFACE_SOCK=str(surf_sock))
        q = subprocess.Popen(
            [
                QEMU, "-M", "imx25-pdk", "-kernel", str(ELF), "-display", "none",
                "-monitor", f"tcp:127.0.0.1:{MON_PORT},server,nowait",
                "-serial", f"file:{serial}",
                "-nic", f"user,hostfwd=udp::{OSC_PORT}-:10023",
                "-drive", f"if=sd,index=0,format=raw,file={sd_copy}",
                "-d", "guest_errors,unimp", "-D", str(qlog), "-no-reboot",
            ],
            env=env,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )

        # Stage 1: Boot & Dual-SHARC Health
        boot_t0 = time.time()
        booted = False
        while time.time() - boot_t0 < 45:
            if serial.exists() and "Board #13: EVALUATION" in serial.read_text(errors="replace"):
                booted = True
                break
            time.sleep(0.2)
        dsp_ready = False
        st = {}
        while time.time() - boot_t0 < 45:
            st = read_stats(stats_path)
            if (
                st.get("mix_booted") == "1"
                and st.get("fx_booted") == "1"
                and osc_rw("/main/st/mix/fader") is not None
            ):
                dsp_ready = True
                break
            time.sleep(0.2)
        time.sleep(0.8)
        st = read_stats(stats_path)
        s1_ok = (
            booted
            and dsp_ready
            and st.get("mix_verify_reply") == "0000073e"
            and st.get("fx_verify_reply") == "0000073e"
            and st.get("mix_unsupported") == "0"
            and st.get("fx_unsupported") == "0"
        )
        record("1. Boot & Dual-SHARC Health", s1_ok,
               f"booted={booted} mix={st.get('mix_verify_reply')} fx={st.get('fx_verify_reply')} "
               f"unsup=({st.get('mix_unsupported')},{st.get('fx_unsupported')})")
        if not s1_ok:
            return 1

        surf = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        surf.connect(str(surf_sock))
        parser = Uart2Parser()
        drain_uart2(surf, parser, 0.5)

        # Normalize console baseline state
        osc_rw("/config/chlink/1-2", 0)
        osc_rw("/main/st/mix/on", 1)
        osc_rw("/main/st/mix/fader", 0.75)
        osc_rw("/main/st/mix/pan", 0.5)
        for ch in ("01", "02"):
            osc_rw(f"/ch/{ch}/mix/on", 1)
            osc_rw(f"/ch/{ch}/mix/st", 1)
            osc_rw(f"/ch/{ch}/mix/fader", 0.75)
            osc_rw(f"/ch/{ch}/mix/pan", 0.0 if ch == "01" else 1.0)
            osc_rw(f"/ch/{ch}/insert/on", 0)
            osc_rw(f"/ch/{ch}/eq/on", 0)
            osc_rw(f"/ch/{ch}/preamp/hpon", 0)
            osc_rw(f"/ch/{ch}/dyn/on", 0)
            osc_rw(f"/ch/{ch}/gate/on", 0)
            osc_rw(f"/ch/{ch}/grp/dca", 0)
            osc_rw(f"/ch/{ch}/grp/mute", 0)
            osc_rw(f"/ch/{ch}/mix/13/pan", 0.5)
            osc_rw(f"/ch/{ch}/mix/15/pan", 0.5)
            for b in range(1, 17):
                osc_rw(f"/ch/{ch}/mix/{b:02d}/on", 1)
                osc_rw(f"/ch/{ch}/mix/{b:02d}/level", 0.0)
        for b in range(1, 17):
            osc_rw(f"/bus/{b:02d}/mix/st", 0)
            osc_rw(f"/bus/{b:02d}/mix/on", 1)
            osc_rw(f"/bus/{b:02d}/mix/fader", 0.75)
        for fr in range(1, 9):
            osc_rw(f"/fxrtn/{fr:02d}/mix/st", 0)
            osc_rw(f"/fxrtn/{fr:02d}/mix/on", 1)
            osc_rw(f"/fxrtn/{fr:02d}/mix/fader", 0.75)

        # Stage 2: Song Passthrough & Live Meters (/meters/1)
        a, b = capture_window(song_out)
        ls, rs = read_wav_window(song_out, a, b)
        l_db, r_db = rms_dbfs(ls), rms_dbfs(rs)
        msock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        msock.settimeout(0.3)
        msock.sendto(make_msg("/xremote"), ("127.0.0.1", OSC_PORT))
        time.sleep(0.1)
        msock.sendto(make_msg("/meters", "/meters/1"), ("127.0.0.1", OSC_PORT))
        m1, m2 = 0.0, 0.0
        mt0 = time.time()
        while time.time() - mt0 < 1.0:
            try:
                pkt, _ = msock.recvfrom(65535)
                if pkt.startswith(b"/meters/1\0") and len(pkt) >= 32:
                    m1, m2 = struct.unpack_from("<ff", pkt, 24)
                    break
            except socket.timeout:
                continue
        msock.close()
        record("2. Song Passthrough & Meters",
               l_db > -30.0 and r_db > -30.0 and m1 > 0.05 and m2 > 0.05,
               f"L={l_db:.2f} dBFS, R={r_db:.2f} dBFS, meter1=({m1:.4f}, {m2:.4f})")

        # Isolate CH1 center-panned for Stages 3..9
        osc_rw("/ch/02/mix/on", 0)
        osc_rw("/ch/01/mix/pan", 0.5)
        a0, b0 = capture_window(song_out)
        ls0, _ = read_wav_window(song_out, a0, b0)
        base_ch1_db = rms_dbfs(ls0)

        # Stage 3: UART2 Hardware Fader & Mute
        send_fader(surf, 4, 0, 1536)  # ~0.375 -> -20 dB vs 0.75
        a1, b1 = capture_window(song_out)
        ls1, _ = read_wav_window(song_out, a1, b1)
        att_db = rms_dbfs(ls1)
        delta_fad = att_db - base_ch1_db
        send_fader(surf, 4, 0, 3072)  # back to 0 dB

        drain_uart2(surf, parser, 0.15)
        send_btn(surf, 4, 0x40)  # CH1 MUTE ON
        fr_m1 = drain_uart2(surf, parser, 0.35)
        mute_lit = any(
            c == ord("L") and brd == 4 and 0xC0 in pl for brd, c, _, pl in fr_m1
        )
        a2, b2 = capture_window(song_out)
        ls2, _ = read_wav_window(song_out, a2, b2)
        muted_db = rms_dbfs(ls2)
        send_btn(surf, 4, 0x40)  # CH1 MUTE OFF
        osc_rw("/ch/01/mix/fader", 0.75)
        record("3. UART2 Fader & Mute",
               -24.0 <= delta_fad <= -16.0 and muted_db < -55.0 and mute_lit,
               f"base={base_ch1_db:.2f} dBFS, att={att_db:.2f} (delta={delta_fad:+.2f} dB), "
               f"muted={muted_db:.2f} dBFS, mute_led={mute_lit}")

        # Stage 4: Pan / Stereo Balance
        osc_rw("/ch/01/mix/pan", 0.0)
        al, bl = capture_window(song_out)
        l_l, r_l = read_wav_window(song_out, al, bl)
        diff_left = rms_dbfs(l_l) - rms_dbfs(r_l)
        osc_rw("/ch/01/mix/pan", 1.0)
        ar, br = capture_window(song_out)
        l_r, r_r = read_wav_window(song_out, ar, br)
        diff_right = rms_dbfs(l_r) - rms_dbfs(r_r)
        osc_rw("/ch/01/mix/pan", 0.5)
        record("4. Pan / Stereo Balance",
               diff_left > 12.0 and diff_right < -12.0,
               f"pan=L (L-R)={diff_left:+.2f} dB, pan=R (L-R)={diff_right:+.2f} dB")

        # Stage 5: 4-Band PEQ & Low-Cut HPF
        osc_rw("/ch/01/eq/on", 1)
        osc_rw("/ch/01/eq/1/type", 2)  # PEQ 80 Hz
        osc_rw("/ch/01/eq/1/f", 0.2007)
        osc_rw("/ch/01/eq/1/q", 0.5)
        osc_rw("/ch/01/eq/4/type", 2)  # PEQ 5500 Hz
        osc_rw("/ch/01/eq/4/f", 0.813)
        osc_rw("/ch/01/eq/4/q", 0.5)

        osc_rw("/ch/01/eq/1/g", 1.0)   # +15 dB @ 80 Hz
        osc_rw("/ch/01/eq/4/g", 0.0)   # -15 dB @ 5.5 kHz
        ae1, be1 = capture_window(song_out)
        le1, _ = read_wav_window(song_out, ae1, be1)
        lo1, hi1 = goertzel_dbfs(le1, 80.0), goertzel_dbfs(le1, 5500.0)

        osc_rw("/ch/01/eq/1/g", 0.0)   # -15 dB @ 80 Hz
        osc_rw("/ch/01/eq/4/g", 1.0)   # +15 dB @ 5.5 kHz
        ae2, be2 = capture_window(song_out)
        le2, _ = read_wav_window(song_out, ae2, be2)
        lo2, hi2 = goertzel_dbfs(le2, 80.0), goertzel_dbfs(le2, 5500.0)
        eq_shift = (lo1 - hi1) - (lo2 - hi2)

        osc_rw("/ch/01/eq/on", 0)
        osc_rw("/ch/01/preamp/hpon", 0)
        ah1, bh1 = capture_window(song_out)
        lh1, _ = read_wav_window(song_out, ah1, bh1)
        bass_flat = goertzel_dbfs(lh1, 80.0)

        osc_rw("/ch/01/preamp/hpon", 1)
        osc_rw("/ch/01/preamp/hpf", 1.0)  # 400 Hz HPF
        ah2, bh2 = capture_window(song_out)
        lh2, _ = read_wav_window(song_out, ah2, bh2)
        bass_hpf = goertzel_dbfs(lh2, 80.0)
        hpf_drop = bass_flat - bass_hpf
        osc_rw("/ch/01/preamp/hpon", 0)
        record("5. 4-Band EQ & Low-Cut HPF",
               eq_shift > 15.0 and hpf_drop > 10.0,
               f"EQ L/H shift={eq_shift:.2f} dB (80Hz {lo1:.1f}->{lo2:.1f}, 5.5kHz {hi1:.1f}->{hi2:.1f}), "
               f"HPF 80Hz drop={hpf_drop:.2f} dB")

        # Stage 6: Dynamics (Compressor & Noise Gate)
        osc_rw("/ch/01/dyn/on", 1)
        osc_rw("/ch/01/dyn/mode", 0)    # COMP
        osc_rw("/ch/01/dyn/thr", 0.333) # -40 dB
        osc_rw("/ch/01/dyn/ratio", 9)   # 10:1
        osc_rw("/ch/01/dyn/mgain", 0.0)
        ad1, bd1 = capture_window(song_out, settle_s=0.35)
        ld1, _ = read_wav_window(song_out, ad1, bd1)
        comp_drop = base_ch1_db - rms_dbfs(ld1)
        osc_rw("/ch/01/dyn/on", 0)

        osc_rw("/ch/01/gate/on", 1)
        osc_rw("/ch/01/gate/mode", 3)   # GATE
        osc_rw("/ch/01/gate/thr", 1.0)   # 0 dB (far above -12 dBFS song)
        osc_rw("/ch/01/gate/range", 1.0) # 60 dB
        osc_rw("/ch/01/gate/hold", 0.0)
        osc_rw("/ch/01/gate/release", 0.0)
        ag1, bg1 = capture_window(song_out, settle_s=0.35)
        lg1, _ = read_wav_window(song_out, ag1, bg1)
        gate_drop = base_ch1_db - rms_dbfs(lg1)
        osc_rw("/ch/01/gate/on", 0)
        record("6. Dynamics (Comp & Gate)",
               comp_drop > 4.0 and gate_drop > 15.0,
               f"Comp drop={comp_drop:.2f} dB, Gate drop={gate_drop:.2f} dB")

        # Stage 7: Sends, Sends on Fader, BUS SENDS Encoder & MixBus 1 Audio
        send_btn(surf, 4, 0x20)  # SEL CH1
        send_btn(surf, 8, 0x02)  # BUS 1-8
        drain_uart2(surf, parser, 0.25)
        send_btn(surf, 8, 0x00)  # SENDS ON FADER ON
        fr_sof = drain_uart2(surf, parser, 0.45)
        sof_d_ok = any(
            c == ord("D") and brd == 8 and b"Ch01" in pl and b"Bus1" in pl
            for brd, c, _, pl in fr_sof
        )

        # Route Bus 1 -> Main LR (CH1 unassigned from Main LR)
        osc_rw("/ch/01/mix/st", 0)
        osc_rw("/bus/01/mix/st", 1)
        osc_rw("/bus/01/mix/on", 1)
        osc_rw("/bus/01/mix/fader", 0.75)
        osc_rw("/ch/01/mix/01/on", 1)
        osc_rw("/ch/01/mix/01/level", 0.0)
        as0, bs0 = capture_window(song_out)
        ls_s0, _ = read_wav_window(song_out, as0, bs0)
        bus_off_db = rms_dbfs(ls_s0)

        # Raise CH1 -> Bus 1 via physical UART2 fader in SENDS ON FADER
        send_fader(surf, 8, 0, 3072)
        as1, bs1 = capture_window(song_out)
        ls_s1, _ = read_wav_window(song_out, as1, bs1)
        bus_on_db = rms_dbfs(ls_s1)

        # Exit SOF & verify accelerated BUS SENDS encoder
        send_btn(surf, 8, 0x00)
        drain_uart2(surf, parser, 0.3)
        send_btn(surf, 1, 0x10)  # BUS 1-4
        drain_uart2(surf, parser, 0.2)
        osc_rw("/ch/01/mix/01/level", 0.0)
        drain_uart2(surf, parser, 0.15)
        surf.sendall(encode_uart2_frame(1, ord("e"), 7, bytes([8])))
        fr_enc = drain_uart2(surf, parser, 0.35)
        enc_lvl = osc_rw("/ch/01/mix/01/level")
        ring_seen = any(c == ord("R") and brd == 1 and sub == 7 for brd, c, sub, _ in fr_enc)
        osc_rw("/ch/01/mix/01/level", 0.0)
        osc_rw("/bus/01/mix/st", 0)
        record("7. Sends & Sends on Fader",
               sof_d_ok and bus_off_db < -60.0 and bus_on_db > -30.0
               and (bus_on_db - bus_off_db) > 25.0 and (enc_lvl or 0.0) > 0.02 and ring_seen,
               f"SOF_D={sof_d_ok}, Bus1 off={bus_off_db:.2f}->on={bus_on_db:.2f} dBFS, "
               f"enc+8->{enc_lvl:.4f}, R_seen={ring_seen}")

        # Stage 8: Effects Rack (FX1..FX4 via Bus 13..16)
        fx_dbs = []
        for fxn, busn in [(1, 13), (2, 14), (3, 15), (4, 16)]:
            osc_rw(f"/fx/{fxn}/source/l", busn)
            osc_rw(f"/fx/{fxn}/source/r", busn)
            osc_rw(f"/bus/{busn:02d}/mix/on", 1)
            osc_rw(f"/bus/{busn:02d}/mix/fader", 0.75)
            osc_rw(f"/fxrtn/{2 * fxn - 1:02d}/mix/pan", 0.0)
            osc_rw(f"/fxrtn/{2 * fxn:02d}/mix/pan", 1.0)
            for rt in (2 * fxn - 1, 2 * fxn):
                osc_rw(f"/fxrtn/{rt:02d}/mix/st", 1)
                osc_rw(f"/fxrtn/{rt:02d}/mix/on", 1)
                osc_rw(f"/fxrtn/{rt:02d}/mix/fader", 0.75)
            osc_rw(f"/ch/01/mix/{busn:02d}/on", 1)
            osc_rw(f"/ch/01/mix/{busn:02d}/level", 0.75)
            afx, bfx = capture_window(song_out, settle_s=0.35, min_frames=10000)
            lfx, _ = read_wav_window(song_out, afx, bfx)
            fx_dbs.append((fxn, rms_dbfs(lfx)))
            osc_rw(f"/ch/01/mix/{busn:02d}/level", 0.0)
            for rt in (2 * fxn - 1, 2 * fxn):
                osc_rw(f"/fxrtn/{rt:02d}/mix/st", 0)
        fx_ok = all(db > -45.0 and (db - bus_off_db) > 20.0 for _, db in fx_dbs)
        record("8. Effects Rack (FX1..FX4)",
               fx_ok,
               ", ".join(f"FX{n}={db:.2f}dBFS" for n, db in fx_dbs))

        # Stage 9: DCA Group & Mute Group
        osc_rw("/ch/01/mix/st", 1)
        osc_rw("/ch/01/mix/on", 1)
        osc_rw("/ch/01/mix/fader", 0.75)
        osc_rw("/ch/01/grp/dca", 1)  # Assign CH1 -> DCA 1
        osc_rw("/dca/1/on", 1)
        osc_rw("/dca/1/fader", 0.1)
        adca, bdca = capture_window(song_out)
        ldca, _ = read_wav_window(song_out, adca, bdca)
        dca_drop = base_ch1_db - rms_dbfs(ldca)
        osc_rw("/dca/1/fader", 0.75)
        osc_rw("/ch/01/grp/dca", 0)

        osc_rw("/ch/01/grp/mute", 1)  # Assign CH1 -> Mute Group 1
        drain_uart2(surf, parser, 0.15)
        send_btn(surf, 0, 0x11)       # Physical M1 button ON
        fr_mg = drain_uart2(surf, parser, 0.35)
        mg_lit = any(c == ord("L") and brd == 0 and 0x91 in pl for brd, c, _, pl in fr_mg)
        amg, bmg = capture_window(song_out)
        lmg, _ = read_wav_window(song_out, amg, bmg)
        mg_db = rms_dbfs(lmg)
        send_btn(surf, 0, 0x11)       # M1 OFF
        osc_rw("/ch/01/grp/mute", 0)
        record("9. DCA & Mute Group",
               dca_drop > 15.0 and mg_db < -55.0 and mg_lit,
               f"DCA1 drop={dca_drop:.2f} dB, M1 muted={mg_db:.2f} dBFS, M1_led={mg_lit}")

        # Return Board 8 to DCA 1-8 so Stage 10 transitions cleanly onto BUS 1-8
        send_btn(surf, 8, 0x01)
        drain_uart2(surf, parser, 0.25)

        # Stage 10: Fader Pages & Bank Switching
        pages_ok = True
        page_summary = []
        for brd, code, expect_d, label in [
            (4, 0x02, 16, "CH17-32"),
            (4, 0x03, 16, "AUX/FX"),
            (4, 0x04, 16, "BUSMSTR"),
            (4, 0x01, 16, "CH1-16"),
            (8, 0x02, 8, "BUS1-8"),
            (8, 0x03, 8, "BUS9-16"),
            (8, 0x04, 8, "MTX/MC"),
            (8, 0x01, 8, "DCA1-8"),
        ]:
            send_btn(surf, brd, code)
            frp = drain_uart2(surf, parser, 0.45)
            d_cnt = sum(1 for b, c, _, _ in frp if c == ord("D") and (b in (4, 5) if brd == 4 else b == 8))
            f_cnt = sum(1 for b, c, _, _ in frp if c == ord("F") and (b in (4, 5) if brd == 4 else b == 8))
            led_on = any(c == ord("L") and b == brd and (0x80 | code) in pl for b, c, _, pl in frp)
            if not (d_cnt == expect_d and f_cnt >= 1 and led_on):
                pages_ok = False
            page_summary.append(f"{label}({d_cnt}/{f_cnt}/{int(led_on)})")
        record("10. Fader Pages & Bank Switching", pages_ok, " ".join(page_summary))

        # Stage 11: EQ Screen LCDC Graphic Window Transparency
        send_btn(surf, 4, 0x20)
        send_btn(surf, 1, 0x0A)  # EQ VIEW
        time.sleep(0.55)
        hmp_cmd(f'pmemsave 0x83e00000 0x78000 "{gw_raw}"')
        hmp_cmd(f'pmemsave 0x83f00000 0x78000 "{fb_raw}"')
        hmp_cmd(f'pmemsave 0x53fbc800 0x800 "{pal_raw}"')
        hmp_cmd(f'screendump "{eq_ppm}"')
        parts = eq_ppm.read_bytes().split(b"\n", 3)
        w, h = map(int, parts[1].split())
        pix = parts[3]
        gw = gw_raw.read_bytes()
        fb = fb_raw.read_bytes()
        pal = struct.unpack("<512I", pal_raw.read_bytes())
        checked = 0
        mismatches = 0
        for y in range(260, 321):
            for x in range(44, 780):
                if gw[y * 1024 + x] == 0:
                    checked += 1
                    v = pal[fb[y * 1024 + x]]
                    r = v & 63; g = (v >> 6) & 63; bl = (v >> 12) & 63
                    exp = ((r << 2) | (r >> 4), (g << 2) | (g >> 4), (bl << 2) | (bl >> 4))
                    off = (y * 800 + x) * 3
                    if (pix[off], pix[off + 1], pix[off + 2]) != exp:
                        mismatches += 1
        eq_ok = (w, h) == (800, 480) and checked > 40000 and mismatches == 0
        record("11. EQ LCDC Graphic Window Transparency", eq_ok,
               f"scanout={w}x{h} checked={checked} mismatches={mismatches}")

        passed = sum(1 for _, ok, _ in results if ok)
        print(f"\nSUMMARY: {passed}/{len(results)} feature tests passed", flush=True)
        return 0 if passed == len(results) else 1
    finally:
        if surf is not None:
            surf.close()
        if q is not None:
            q.terminate()
        dsp.terminate()
        for proc in (q, dsp):
            if proc is not None:
                try:
                    proc.wait(timeout=4)
                except subprocess.TimeoutExpired:
                    proc.kill()


if __name__ == "__main__":
    sys.exit(main())
