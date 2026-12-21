#!/usr/bin/env python3
"""End-to-end virtual AES50 regression: real X32 firmware + native S16 emulator.

Validation performed:
  * QEMU/booted X32 firmware forwards live FPGA routing writes.
  * s16-server connects its AES50-A port to x32emu's AES50-A endpoint.
  - RackWorks-style 16-channel PCM input on S16 XLR 1 reaches the X32 input meter
    after /config/routing/IN/1-8 selects AES50 A1-8.
  * X32 AES50-A output 1-8 can be routed directly back from AES50 A1-8 and appears
    on S16 XLR output 1 in Standard mode.
  * A control-plane cable disconnect drops both link endpoints and silences audio;
    reconnecting restores it.
"""
import math
import os
import pathlib
import queue
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
QEMU = os.environ.get("QEMU", str(pathlib.Path.home() / "qemu/build/qemu-system-arm"))
EMU = os.environ.get("X32EMU", str(ROOT / "build" / "x32emu"))
ELF = os.environ.get("ELF", str(ROOT / "run4" / "dcpapp.elf"))
SD_TEMPLATE = os.environ.get("SD", str(ROOT / "run" / "sd_core.img"))
WORK = pathlib.Path(os.environ.get("WORK", "/tmp/x32-s16-aes50-regress"))
OSC_PORT = int(os.environ.get("OSC_PORT", "10077"))
MON_PORT = int(os.environ.get("MON_PORT", "4677"))
A50A_PORT = int(os.environ.get("A50A_PORT", "49321"))
A50B_PORT = int(os.environ.get("A50B_PORT", "49322"))
S16_CTL_PORT = int(os.environ.get("S16_CTL_PORT", "49323"))
S16_PCM_PORT = int(os.environ.get("S16_PCM_PORT", "49324"))
SECS = int(os.environ.get("SECS", "120"))
S16_MAGIC = 0x50363153
FRAME = 960
IN_CH = 16
OUT_CH = 42


def pad4(b):
    return b + b"\x00" * ((4 - len(b) % 4) % 4)


def osc_msg(addr, *args):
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
    try:
        text = path.read_text(errors="replace")
    except FileNotFoundError:
        return d
    for line in text.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            d[k.strip()] = v.strip()
    return d


def ctl_cmd(cmd, expect=True):
    with socket.create_connection(("127.0.0.1", S16_CTL_PORT), timeout=2) as s:
        hello = s.recv(200)
        if not hello.startswith(b"OK"):
            raise RuntimeError("bad S16 control greeting %r" % hello)
        s.sendall(cmd.encode() + b"\n")
        out = s.recv(4096).decode(errors="replace")
        if expect and not out.startswith("OK"):
            raise RuntimeError("control command %r failed: %r" % (cmd, out))
        return out


class S16PcmClient(threading.Thread):
    """Continuously feeds a sine on XLR input 1 and parses the 42 output taps."""

    def __init__(self):
        super().__init__(daemon=True, name="s16-pcm-test")
        self.stop_flag = threading.Event()
        self.blocks = queue.Queue()
        self.error = None
        self.tx_packets = 0
        self.rx_packets = 0

    def run(self):
        try:
            self._run()
        except Exception as exc:
            self.error = exc

    def packet_input(self, seq):
        payload = bytearray()
        base = seq * FRAME
        for f in range(FRAME):
            t = (base + f) / 48000.0
            vals = [int(12000 * math.sin(2.0 * math.pi * 1000.0 * t))] + [0] * 15
            for v in vals:
                payload += struct.pack("<h", v)
        return struct.pack("<IIII", S16_MAGIC, seq, FRAME, IN_CH) + payload

    def _run(self):
        s = socket.create_connection(("127.0.0.1", S16_PCM_PORT), timeout=2)
        s.settimeout(0.005)
        seq = 0
        buf = bytearray()
        # Prefill the emulator input ring before entering the steady send cycle.
        for _ in range(2):
            s.sendall(self.packet_input(seq))
            seq += 1
            self.tx_packets += 1
        next_tx = time.monotonic()
        while not self.stop_flag.is_set():
            now = time.monotonic()
            if now >= next_tx:
                s.sendall(self.packet_input(seq))
                seq += 1
                self.tx_packets += 1
                next_tx = now + FRAME / 48000.0
            try:
                data = s.recv(65536)
                if not data:
                    raise EOFError("S16 PCM closed")
                buf += data
            except socket.timeout:
                pass
            while len(buf) >= 16:
                magic, rseq, frames, ch = struct.unpack("<IIII", buf[:16])
                if magic != S16_MAGIC:
                    raise RuntimeError("bad S16 PCM magic %08x" % magic)
                n = frames * ch * 2
                if len(buf) < 16 + n:
                    break
                payload = bytes(buf[16:16+n])
                del buf[:16+n]
                vals = struct.unpack("<%dh" % (frames * ch), payload)
                self.blocks.put((rseq, frames, ch, vals))
                self.rx_packets += 1
            time.sleep(0.001)
        s.close()

    def stop(self):
        self.stop_flag.set()
        self.join(timeout=2)


def drain_recent_blocks(pcm, seconds=0.35):
    """Drain output blocks for a while and return the newest collected block."""
    end = time.time() + seconds
    newest = None
    while time.time() < end:
        try:
            newest = pcm.blocks.get(timeout=0.05)
        except queue.Empty:
            pass
    return newest


def drain_meters(sock, duration_s=0.5):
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


def wait_for(pred, timeout, label):
    end = time.time() + timeout
    while time.time() < end:
        v = pred()
        if v:
            return v
        time.sleep(0.1)
    raise RuntimeError("timed out waiting for " + label)


def main():
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)
    for name in ("dsp.sock", "dsp-stats.txt", "s16-stats.txt", "serial.log", "qemu.log", "dsp.log", "s16.log"):
        (WORK / name).unlink(missing_ok=True)
    sd = WORK / "sd.img"
    shutil.copyfile(SD_TEMPLATE, sd)

    dsp_log = open(WORK / "dsp.log", "w")
    s16_log = open(WORK / "s16.log", "w")
    procs = []
    pcm = None
    osc = None
    try:
        dsp = subprocess.Popen([
            EMU, "dsp-server", "--sock", str(WORK / "dsp.sock"),
            "--tone-ch", "0", "--stats", str(WORK / "dsp-stats.txt"), "--verbose",
            "--aes50a", f"tcp:127.0.0.1:{A50A_PORT}",
            "--aes50b", f"tcp:127.0.0.1:{A50B_PORT}",
        ], stdout=dsp_log, stderr=dsp_log)
        procs.append(dsp)
        wait_for(lambda: (WORK / "dsp.sock").exists(), 5, "dsp socket")

        env = dict(os.environ, X32_DSP_SOCK=str(WORK / "dsp.sock"))
        qemu = subprocess.Popen([
            QEMU, "-M", "imx25-pdk", "-kernel", ELF, "-display", "none",
            "-monitor", f"tcp:127.0.0.1:{MON_PORT},server,nowait",
            "-serial", f"file:{WORK / 'serial.log'}",
            "-nic", f"user,hostfwd=udp::{OSC_PORT}-:10023",
            "-drive", f"if=sd,index=0,format=raw,file={sd}",
            "-d", "guest_errors", "-D", str(WORK / "qemu.log"), "-no-reboot",
        ], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        procs.append(qemu)

        s16 = subprocess.Popen([
            EMU, "s16-server",
            "--ctl", f"tcp:127.0.0.1:{S16_CTL_PORT}",
            "--pcm", f"tcp:127.0.0.1:{S16_PCM_PORT}",
            "--stats", str(WORK / "s16-stats.txt"),
            "--mode", "standard",
            "--aes50a-connect", f"tcp:127.0.0.1:{A50A_PORT}",
        ], stdout=s16_log, stderr=s16_log)
        procs.append(s16)

        def booted():
            try:
                return "Board #13: EVALUATION" in (WORK / "serial.log").read_text(errors="replace")
            except FileNotFoundError:
                return False
        wait_for(booted, 45, "X32 firmware boot")

        def linked():
            xs = read_stats(WORK / "dsp-stats.txt")
            ss = read_stats(WORK / "s16-stats.txt")
            return (xs.get("aes50a_connected") == "1" and ss.get("aes50a_connected") == "1" and
                    int(xs.get("aes50a_rx_frames", "0")) > 1000 and
                    int(ss.get("aes50a_rx_frames", "0")) > 1000)
        wait_for(linked, 15, "AES50-A link frame exchange")

        pcm = S16PcmClient()
        pcm.start()
        time.sleep(0.3)
        if pcm.error:
            raise RuntimeError("PCM client failed: %r" % (pcm.error,))

        osc = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        osc.bind(("0.0.0.0", 0))
        osc.settimeout(0.15)
        for pkt in (
            osc_msg("/config/routing/IN/1-8", 4),       # AES50 A1-8 -> console inputs 1-8
            osc_msg("/config/routing/AES50A/1-8", 4),   # AES50 A1-8 -> AES50 A outputs 1-8
            osc_msg("/xremote"),
            osc_msg("/meters", "/meters/1"),
        ):
            osc.sendto(pkt, ("127.0.0.1", OSC_PORT))
            time.sleep(0.08)

        # Input direction: XLR1 -> S16 preamp -> S16 AES50-A TX1 -> X32 FPGA RX A1 -> meter CH1.
        best_meter = 0.0
        end = time.time() + 8
        while time.time() < end and best_meter < 0.04:
            osc.sendto(osc_msg("/xremote"), ("127.0.0.1", OSC_PORT))
            for blob in drain_meters(osc, 0.35):
                if blob:
                    best_meter = max(best_meter, blob[0])
        print("input meter peak %.5f" % best_meter)

        # Output direction: direct FPGA loopback A1-8 -> S16 AES50-A RX1 -> Standard XLR out 1.
        newest = None
        best_xlr = 0
        end = time.time() + 8
        while time.time() < end and best_xlr < 5000:
            blk = drain_recent_blocks(pcm, 0.35)
            if blk:
                newest = blk
                _, frames, ch, vals = blk
                xlr1 = vals[0::ch]
                best_xlr = max(best_xlr, max(map(abs, xlr1)))
        print("S16 XLR1 output peak %d" % best_xlr)

        # Cable/link-down behavior.
        ctl_cmd("disconnect a")
        # X32 input meters have a slow peak-fall characteristic; give the
        # silent input several seconds, then discard stale queued meter blobs
        # before taking the down measurement.
        time.sleep(2.8)
        xs_down = read_stats(WORK / "dsp-stats.txt")
        ss_down = read_stats(WORK / "s16-stats.txt")
        osc.sendto(osc_msg("/xremote"), ("127.0.0.1", OSC_PORT))
        drain_meters(osc, 0.25)
        down_meter = 0.0
        osc.sendto(osc_msg("/xremote"), ("127.0.0.1", OSC_PORT))
        for blob in drain_meters(osc, 0.7):
            if blob:
                down_meter = max(down_meter, blob[0])
        blk = drain_recent_blocks(pcm, 0.4)
        down_xlr = 0
        if blk:
            _, _, ch, vals = blk
            down_xlr = max(map(abs, vals[0::ch]))
        print("after disconnect: x32_conn=%s s16_conn=%s meter=%.5f xlr=%d" %
              (xs_down.get("aes50a_connected"), ss_down.get("aes50a_connected"), down_meter, down_xlr))

        ctl_cmd("connect a tcp:127.0.0.1:%d" % A50A_PORT)
        wait_for(lambda: read_stats(WORK / "dsp-stats.txt").get("aes50a_connected") == "1",
                 8, "AES50 reconnect")
        time.sleep(1.0)
        rec_meter = 0.0
        end = time.time() + 5
        while time.time() < end and rec_meter < 0.04:
            osc.sendto(osc_msg("/xremote"), ("127.0.0.1", OSC_PORT))
            for blob in drain_meters(osc, 0.35):
                if blob:
                    rec_meter = max(rec_meter, blob[0])
        print("reconnected meter peak %.5f" % rec_meter)

        xs = read_stats(WORK / "dsp-stats.txt")
        ss = read_stats(WORK / "s16-stats.txt")
        print("x32 stats aes50a rx=%s tx=%s underruns=%s; s16 rx=%s tx=%s underruns=%s" %
              (xs.get("aes50a_rx_frames"), xs.get("aes50a_tx_frames"), xs.get("aes50a_rx_underruns"),
               ss.get("aes50a_rx_frames"), ss.get("aes50a_tx_frames"), ss.get("aes50a_rx_underruns")))
        print("pcm tx=%d rx=%d" % (pcm.tx_packets, pcm.rx_packets))

        checks = [
            (best_meter > 0.04, "S16 XLR input reached X32 AES50 input/meter"),
            (best_xlr > 5000, "X32 AES50 output reached S16 XLR output"),
            (xs_down.get("aes50a_connected") == "0" and ss_down.get("aes50a_connected") == "0",
             "control disconnect dropped both ends"),
            (down_meter < 0.01 and down_xlr < 500, "disconnect silenced both directions"),
            (rec_meter > 0.04, "reconnect restored S16->X32 audio"),
            (pcm.error is None, "PCM client stayed healthy"),
        ]
        failed = False
        for ok, label in checks:
            print("%s %s" % ("PASS" if ok else "FAIL", label))
            failed |= not ok
        if failed:
            print("--- dsp tail ---")
            print((WORK / "dsp.log").read_text(errors="replace")[-3000:])
            print("--- s16 tail ---")
            print((WORK / "s16.log").read_text(errors="replace")[-2000:])
            return 1
        print("PASS: native X32 <-> S16 virtual AES50 audio/link regression")
        return 0
    finally:
        if pcm:
            pcm.stop()
        if osc:
            osc.close()
        for p in reversed(procs):
            if p.poll() is None:
                p.terminate()
        for p in reversed(procs):
            try:
                p.wait(timeout=8)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait(timeout=3)
        dsp_log.close()
        s16_log.close()


if __name__ == "__main__":
    sys.exit(main())
