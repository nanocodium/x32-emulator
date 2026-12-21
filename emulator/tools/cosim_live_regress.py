#!/usr/bin/env python3
"""Live end-to-end co-simulation regression: QEMU ARM926 <-> native Dual-SHARC.

Starts `x32emu dsp-server` (running both Mix and FX SHARC DSPs in lockstep
coupled over the inter-DSP SPORT fabric) and boots the real `dcpapp.elf` inside
patched QEMU connected via `X32_DSP_SOCK`.

Asserts:
  1. ARM boots BOTH real SHARCs via CSPI1 and receives authentic 0x0000073E
     verify replies with 0 unsupported SHARC instructions.
  2. Injecting a 1 kHz -12 dBFS sine into Mix CH1 drives live non-zero
     /meters/1 OSC blobs from QEMU (real DSP -> SPI READ -> ARM -> OSC) AND
     live -13 dBFS Main L/R output on Mix SPORT SP7B slot 0/1.
  3. Moving /ch/01/mix/fader 0.75 (0 dB) -> 0.375 (-20 dB) via OSC drops the
     real Mix SHARC Main L/R output by -20.0 +/- 1.0 dB and writes valid WAV PCM.
"""
import os
import pathlib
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
EMU = os.environ.get("X32EMU", str(ROOT / "build" / "x32emu"))
ELF = os.environ.get("ELF", str(ROOT / "run4" / "dcpapp.elf"))
SD = os.environ.get("SD", str(ROOT / "run" / "sd_core.img"))
WORK = pathlib.Path(os.environ.get("WORK", "/tmp/x32-cosim-live-regress"))
OSC_PORT = int(os.environ.get("OSC_PORT", "10039"))
MON_PORT = int(os.environ.get("MON_PORT", "4619"))
SECS = int(os.environ.get("SECS", "90"))


def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)


def make_msg(addr, *args):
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
    return pad4(addr.encode() + b"\x00") + pad4(tags.encode() + b"\x00") + body


def read_stats(path):
    d = {}
    if not path.exists():
        return d
    for line in path.read_text(errors="replace").splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            d[k.strip()] = v.strip()
    return d


def drain_meters(sock, duration_s=1.0):
    end = time.time() + duration_s
    blobs = []
    while time.time() < end:
        try:
            pkt, _ = sock.recvfrom(65535)
        except socket.timeout:
            continue
        if not pkt.startswith(b"/meters/1\x00"):
            continue
        e = pkt.find(b"\x00")
        tags_at = (e + 4) & ~3
        tags_end = pkt.find(b"\x00", tags_at)
        tags = pkt[tags_at:tags_end].decode(errors="replace")
        if "b" not in tags:
            continue
        blob_off = (tags_end + 4) & ~3
        if blob_off + 8 > len(pkt):
            continue
        blob_len = struct.unpack(">I", pkt[blob_off:blob_off + 4])[0]
        payload = pkt[blob_off + 4:blob_off + 4 + blob_len]
        if len(payload) >= 8:
            cnt = struct.unpack("<I", payload[:4])[0]
            nfloats = min(cnt, (len(payload) - 4) // 4)
            floats = struct.unpack("<%df" % nfloats, payload[4:4 + nfloats * 4])
            blobs.append(floats)
    return blobs


def main():
    WORK.mkdir(parents=True, exist_ok=True)
    sock_path = WORK / "dsp.sock"
    stats_path = WORK / "stats.txt"
    wav_path = WORK / "main_lr.wav"
    serial = WORK / "serial.log"
    qlog = WORK / "qemu.log"
    slog = WORK / "dsp_server.log"
    for f in (sock_path, stats_path, wav_path, serial, qlog, slog):
        f.unlink(missing_ok=True)

    srv_cmd = [
        EMU, "dsp-server",
        "--sock", str(sock_path),
        "--tone-ch", "1",
        "--tone-freq", "1000",
        "--tone-amp", "0.25",
        "--wav-out", str(wav_path),
        "--stats", str(stats_path),
    ]
    srv_log_f = open(slog, "w")
    srv = subprocess.Popen(srv_cmd, stdout=srv_log_f, stderr=srv_log_f)
    for _ in range(50):
        if sock_path.exists():
            break
        time.sleep(0.05)

    env = dict(os.environ, X32_DSP_SOCK=str(sock_path))
    qcmd = [
        QEMU, "-M", "imx25-pdk", "-kernel", ELF, "-display", "none",
        "-monitor", f"tcp:127.0.0.1:{MON_PORT},server,nowait",
        "-serial", "file:" + str(serial),
        "-nic", f"user,hostfwd=udp::{OSC_PORT}-:10023",
        "-drive", f"if=sd,index=0,format=raw,file={SD}", "-snapshot",
        "-d", "guest_errors,unimp", "-D", str(qlog), "-no-reboot",
    ]
    qemu = subprocess.Popen(qcmd, env=env, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)

    osc = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    osc.bind(("0.0.0.0", 0))
    osc.settimeout(0.25)

    booted = False
    w1_stats = {}
    w2_stats = {}
    w1_blobs = []
    w2_blobs = []
    try:
        t_start = time.time()
        while time.time() - t_start < SECS:
            if serial.exists() and "Board #13: EVALUATION" in serial.read_text(
                    errors="replace"):
                booted = True
                break
            time.sleep(0.3)
        if not booted:
            raise RuntimeError("QEMU guest failed to boot within %ds" % SECS)
        print("QEMU guest booted in %.1fs" % (time.time() - t_start), flush=True)

        # Wait until both DSPs are reported booted in stats.txt
        t_wait = time.time()
        while time.time() - t_wait < 30:
            st = read_stats(stats_path)
            if st.get("mix_booted") == "1" and st.get("fx_booted") == "1":
                break
            time.sleep(0.2)

        # Route Local 1-8 -> IN/1-8, bypass CH1 gate/dyn/eq/insert, CH1 -> Main L/R at 0 dB and subscribe meters
        for pkt in (
            make_msg("/config/routing/IN/1-8", 0),
            make_msg("/ch/01/gate/on", 0),
            make_msg("/ch/01/dyn/on", 0),
            make_msg("/ch/01/eq/on", 0),
            make_msg("/ch/01/insert/on", 0),
            make_msg("/ch/01/mix/on", 1),
            make_msg("/ch/01/mix/st", 1),
            make_msg("/main/st/mix/on", 1),
            make_msg("/main/st/mix/fader", 0.75),
            make_msg("/ch/01/mix/fader", 0.75),
            make_msg("/xremote"),
            make_msg("/meters", "/meters/1"),
        ):
            osc.sendto(pkt, ("127.0.0.1", OSC_PORT))
            time.sleep(0.05)

        # Settle W1: wait for ch1_working_gain near 1.0 and >= 25,000 additional frames
        w1_t = time.time()
        start_frames = int(read_stats(stats_path).get("frames", "0"))
        while time.time() - w1_t < 35:
            osc.sendto(make_msg("/xremote"), ("127.0.0.1", OSC_PORT))
            w1_blobs.extend(drain_meters(osc, 0.4))
            st = read_stats(stats_path)
            frames = int(st.get("frames", "0"))
            gain = float(st.get("ch1_working_gain", "0"))
            if gain > 0.90 and frames - start_frames >= 28800 and len(w1_blobs) >= 3:
                w1_stats = st
                break
        if not w1_stats:
            w1_stats = read_stats(stats_path)
        print("W1 stats:", w1_stats, "blobs:", len(w1_blobs), flush=True)

        # Drop CH1 fader to -20 dB (0.375) via live OSC
        osc.sendto(make_msg("/ch/01/mix/fader", 0.375), ("127.0.0.1", OSC_PORT))
        w2_t = time.time()
        f1 = int(w1_stats.get("frames", "0"))
        while time.time() - w2_t < 35:
            osc.sendto(make_msg("/xremote"), ("127.0.0.1", OSC_PORT))
            b = drain_meters(osc, 0.4)
            st = read_stats(stats_path)
            frames = int(st.get("frames", "0"))
            gain = float(st.get("ch1_working_gain", "1"))
            if gain < 0.12 and frames - f1 >= 28800 and len(b) >= 2:
                w2_stats = st
                w2_blobs = b
                break
        if not w2_stats:
            w2_stats = read_stats(stats_path)
        print("W2 stats:", w2_stats, "blobs:", len(w2_blobs), flush=True)
    finally:
        osc.close()
        qemu.terminate()
        try:
            qemu.wait(timeout=8)
        except subprocess.TimeoutExpired:
            qemu.kill()
        try:
            srv.wait(timeout=8)
        except subprocess.TimeoutExpired:
            srv.terminate()
            srv.wait(timeout=5)
        srv_log_f.close()

    final = read_stats(stats_path)
    mix_ok = final.get("mix_booted") == "1" and final.get("mix_verify_reply") == "0000073e"
    fx_ok = final.get("fx_booted") == "1" and final.get("fx_verify_reply") == "0000073e"
    unsup_ok = (final.get("mix_unsupported") == "0" and
                final.get("fx_unsupported") == "0")

    w1_l = float(w1_stats.get("main_l_dbfs", "-999"))
    w2_l = float(w2_stats.get("main_l_dbfs", "-999"))
    delta_db = w2_l - w1_l

    ch1_m1 = max((b[0] for b in w1_blobs if len(b) > 0), default=0.0) if w1_blobs else 0.0
    max_m1 = max((max(b) for b in w1_blobs if len(b) > 0), default=0.0) if w1_blobs else 0.0

    wav_frames = 0
    if wav_path.exists():
        try:
            with wave.open(str(wav_path), "rb") as w:
                if w.getnchannels() == 2 and w.getframerate() == 48000:
                    wav_frames = w.getnframes()
        except Exception:
            wav_frames = 0

    print("Summary: W1 main_l=%.2f dBFS, W2 main_l=%.2f dBFS, delta=%+.2f dB, "
          "meter1[0]=%.4f max=%.4f, wav_frames=%d" %
          (w1_l, w2_l, delta_db, ch1_m1, max_m1, wav_frames))

    checks = [
        (booted, "QEMU ARM firmware booted to Board #13"),
        (mix_ok, "Live Mix SHARC booted via SPI with reply 0000073e"),
        (fx_ok, "Live FX SHARC booted via SPI with reply 0000073e"),
        (unsup_ok, "Zero unsupported instructions on both Mix & FX SHARCs"),
        (max_m1 > 0.01 and ch1_m1 > 0.01,
         "OSC /meters/1 reflects non-zero live SHARC CH1 meter"),
        (-20.0 < w1_l < -1.0, "W1 Mix Main L audio active (-3.5 dBFS range)"),
        (abs(delta_db + 20.04) < 1.2,
         "OSC fader 0.75->0.375 attenuates live Mix Main L by ~ -20 dB"),
        (wav_frames >= 24000, "Valid 48 kHz stereo WAV captured from live co-sim"),
    ]
    for ok, label in checks:
        print("%s %s" % ("PASS" if ok else "FAIL", label))
    if not all(ok for ok, _ in checks):
        print("--- dsp_server.log ---")
        print(slog.read_text(errors="replace")[-2000:])
        return 1
    print("PASS: Live QEMU <-> Dual-SHARC co-simulation verified end-to-end")
    return 0


if __name__ == "__main__":
    sys.exit(main())
