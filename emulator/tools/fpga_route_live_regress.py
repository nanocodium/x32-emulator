#!/usr/bin/env python3
"""Live end-to-end FPGA routing matrix regression: OSC -> ARM CSPI2 -> FPGA -> SHARC.

Boots QEMU (dcpapp.elf) + x32emu dsp-server with a 1 kHz tone ONLY on Local In 1:
  1. W1 (/config/routing/IN/1-8 = 0, Local 1-8): CH1 meter and Mix Main L active (~ -3.5 dBFS).
  2. W2 (/config/routing/IN/1-8 = 1, Local 9-16): QEMU x32-fpga forwards the 8 new CSPI2
     0x000700xx routing writes (cs=2) to dsp-server; Mix SP0A CH1 unpatches to silence
     (> 40 dB drop, Main L < -60 dBFS, /meters/1[0] drops near zero).
  3. W3 (/config/routing/IN/1-8 = 0, Local 1-8): Mix CH1 audio and meter recover.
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
if not pathlib.Path(_DEFAULT_QEMU).exists() and (
        pathlib.Path.home() / "qemu/build/qemu-system-arm").exists():
    _DEFAULT_QEMU = str(pathlib.Path.home() / "qemu/build/qemu-system-arm")
QEMU = os.environ.get("QEMU", _DEFAULT_QEMU)
EMU = os.environ.get("X32EMU", str(ROOT / "build" / "x32emu"))
ELF = os.environ.get("ELF", str(ROOT / "run4" / "dcpapp.elf"))
SD = os.environ.get("SD", str(ROOT / "run" / "sd_core.img"))
WORK = pathlib.Path(os.environ.get("WORK", "/tmp/x32-fpga-route-regress"))
OSC_PORT = int(os.environ.get("OSC_PORT", "10042"))
MON_PORT = int(os.environ.get("MON_PORT", "4622"))
SECS = int(os.environ.get("SECS", "100"))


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


def drain_meters(sock, duration_s=0.6):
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
            blobs.append(struct.unpack("<%df" % nfloats, payload[4:4 + nfloats * 4]))
    return blobs


def main():
    WORK.mkdir(parents=True, exist_ok=True)
    sock_path = WORK / "dsp.sock"
    stats_path = WORK / "stats.txt"
    serial = WORK / "serial.log"
    qlog = WORK / "qemu.log"
    slog = WORK / "dsp_server.log"
    for f in (sock_path, stats_path, serial, qlog, slog):
        f.unlink(missing_ok=True)

    srv_log_f = open(slog, "w")
    srv = subprocess.Popen(
        [EMU, "dsp-server", "--sock", str(sock_path),
         "--tone-ch", "1", "--tone-freq", "1000", "--tone-amp", "0.25",
         "--stats", str(stats_path), "--verbose"],
        stdout=srv_log_f, stderr=srv_log_f,
    )
    for _ in range(50):
        if sock_path.exists():
            break
        time.sleep(0.05)

    env = dict(os.environ, X32_DSP_SOCK=str(sock_path))
    qemu = subprocess.Popen(
        [QEMU, "-M", "imx25-pdk", "-kernel", ELF, "-display", "none",
         "-monitor", f"tcp:127.0.0.1:{MON_PORT},server,nowait",
         "-serial", f"file:{serial}",
         "-nic", f"user,hostfwd=udp::{OSC_PORT}-:10023",
         "-drive", f"if=sd,index=0,format=raw,file={SD}", "-snapshot",
         "-d", "guest_errors", "-D", str(qlog), "-no-reboot"],
        env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )

    osc = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    osc.bind(("0.0.0.0", 0))
    osc.settimeout(0.2)

    booted = False
    w1_st, w2_st, w3_st = {}, {}, {}
    w1_b, w2_b, w3_b = [], [], []
    try:
        t0 = time.time()
        while time.time() - t0 < SECS:
            if serial.exists() and "Board #13: EVALUATION" in serial.read_text(errors="replace"):
                booted = True
                break
            time.sleep(0.3)
        if not booted:
            raise RuntimeError("QEMU boot timed out")

        tw = time.time()
        while time.time() - tw < 30:
            st = read_stats(stats_path)
            if st.get("mix_booted") == "1" and st.get("fx_booted") == "1" and int(st.get("fpga_route_writes", "0")) >= 100:
                break
            time.sleep(0.2)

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

        # W1: Default IN/1-8 = 0 (Local 1-8)
        f0 = int(read_stats(stats_path).get("frames", "0"))
        tw = time.time()
        while time.time() - tw < 30:
            osc.sendto(make_msg("/xremote"), ("127.0.0.1", OSC_PORT))
            w1_b.extend(drain_meters(osc, 0.4))
            st = read_stats(stats_path)
            if (float(st.get("ch1_working_gain", "0")) > 0.90 and
                    int(st.get("frames", "0")) - f0 >= 28800 and len(w1_b) >= 3):
                w1_st = st
                break
        if not w1_st:
            w1_st = read_stats(stats_path)

        # W2: Switch IN/1-8 -> 1 (Local 9-16, silent)
        rc0 = int(w1_st.get("fpga_route_changes", "0"))
        osc.sendto(make_msg("/config/routing/IN/1-8", 1), ("127.0.0.1", OSC_PORT))
        f1 = int(w1_st.get("frames", "0"))
        # Wait briefly for QEMU to finish sending the 8 route updates before sampling W2 meters
        t_sw = time.time()
        while time.time() - t_sw < 10:
            st = read_stats(stats_path)
            if int(st.get("fpga_route_changes", "0")) >= rc0 + 8:
                break
            time.sleep(0.1)
        f1_after = int(read_stats(stats_path).get("frames", "0"))
        tw = time.time()
        w2_b_all = []
        while time.time() - tw < 30:
            osc.sendto(make_msg("/xremote"), ("127.0.0.1", OSC_PORT))
            b = drain_meters(osc, 0.4)
            w2_b_all.extend(b)
            st = read_stats(stats_path)
            if int(st.get("frames", "0")) - f1_after >= 36000 and len(b) >= 1:
                w2_st = st
                w2_b = b
                break
        if not w2_st:
            w2_st = read_stats(stats_path)

        # W3: Switch IN/1-8 -> 0 (Local 1-8, tone returns)
        rc1 = int(w2_st.get("fpga_route_changes", "0"))
        osc.sendto(make_msg("/config/routing/IN/1-8", 0), ("127.0.0.1", OSC_PORT))
        t_sw = time.time()
        while time.time() - t_sw < 10:
            st = read_stats(stats_path)
            if int(st.get("fpga_route_changes", "0")) >= rc1 + 8:
                break
            time.sleep(0.1)
        f2_after = int(read_stats(stats_path).get("frames", "0"))
        tw = time.time()
        while time.time() - tw < 30:
            osc.sendto(make_msg("/xremote"), ("127.0.0.1", OSC_PORT))
            b = drain_meters(osc, 0.4)
            st = read_stats(stats_path)
            if int(st.get("frames", "0")) - f2_after >= 36000 and len(b) >= 1:
                w3_st = st
                w3_b = b
                break
        if not w3_st:
            w3_st = read_stats(stats_path)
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

    w1_l = float(w1_st.get("main_l_dbfs", "-999"))
    w2_l = float(w2_st.get("main_l_dbfs", "-999"))
    w3_l = float(w3_st.get("main_l_dbfs", "-999"))
    m1 = max((b[0] for b in w1_b if len(b) > 0), default=0.0)
    m2 = w2_b[-1][0] if w2_b and len(w2_b[-1]) > 0 else 1.0
    m3 = max((b[0] for b in w3_b if len(b) > 0), default=0.0)
    rc_w1 = int(w1_st.get("fpga_route_changes", "0"))
    rc_w2 = int(w2_st.get("fpga_route_changes", "0"))
    rc_w3 = int(w3_st.get("fpga_route_changes", "0"))

    print("Summary: W1=%.2f dBFS (m=%.4f, rc=%d), W2=%.2f dBFS (m=%.4f, rc=%d), W3=%.2f dBFS (m=%.4f, rc=%d)"
          % (w1_l, m1, rc_w1, w2_l, m2, rc_w2, w3_l, m3, rc_w3))
    checks = [
        (booted, "QEMU booted to Board #13"),
        (rc_w1 >= 100, "Boot-time FPGA routing table forwarded to dsp-server"),
        (rc_w2 >= rc_w1 + 8 and rc_w3 >= rc_w2 + 8,
         "OSC /config/routing/IN/1-8 changes triggered 8+ FPGA route updates each way"),
        (-15.0 < w1_l < -1.0 and m1 > 0.01,
         "W1 (Local 1-8): CH1 tone active at Main L & meter"),
        (w2_l < -60.0 and (w1_l - w2_l) > 40.0 and m2 < 0.01,
         "W2 (Local 9-16): CH1 unpatched to silence (> 40 dB drop)"),
        (abs(w3_l - w1_l) < 1.0 and m3 > 0.01,
         "W3 (Local 1-8): CH1 audio & meter recovered within 1.0 dB of W1"),
    ]
    for ok, label in checks:
        print("%s %s" % ("PASS" if ok else "FAIL", label))
    if not all(ok for ok, _ in checks):
        print(slog.read_text(errors="replace")[-1500:])
        return 1
    print("PASS: Dynamic FPGA routing-table -> SPORT audio matrix verified end-to-end")
    return 0


if __name__ == "__main__":
    sys.exit(main())
