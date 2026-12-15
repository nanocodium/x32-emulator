#!/usr/bin/env python3
"""End-to-end regression for genuine S16 MCU firmware execution.

This starts the real X32 firmware emulation, the S16 FPGA/audio fabric, and a
second Cortex-M3 QEMU instance running the genuine decoded S16 application.
It validates firmware boot, the FPGA register bridge, genuine MIDI/head-amp
control, and bidirectional AES50 audio.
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
S16_FLASH = os.environ.get("S16_FLASH", "/mnt/data/x32/tmp/s16fw_analysis/s16_flash_boot.bin")
WORK = pathlib.Path(os.environ.get("WORK", "/tmp/x32-s16-firmware-regress"))
def choose_port(env_name, preferred, udp=False):
    if env_name in os.environ:
        return int(os.environ[env_name])
    kind = socket.SOCK_DGRAM if udp else socket.SOCK_STREAM
    for port in range(preferred, preferred + 500):
        s = socket.socket(socket.AF_INET, kind)
        try:
            s.bind(("127.0.0.1", port))
            return port
        except OSError:
            pass
        finally:
            s.close()
    s = socket.socket(socket.AF_INET, kind)
    try:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]
    finally:
        s.close()


OSC_PORT = choose_port("OSC_PORT", 10078, udp=True)
MON_PORT = choose_port("MON_PORT", 4678)
A50A_PORT = choose_port("A50A_PORT", 49331)
A50A_TAP_PORT = choose_port("A50A_TAP_PORT", 49340)
S16_CTL_PORT = choose_port("S16_CTL_PORT", 49333)
S16_PCM_PORT = choose_port("S16_PCM_PORT", 49334)
HEADAMP_PORT = choose_port("HEADAMP_PORT", 49335)
MIDI_PORT = choose_port("MIDI_PORT", 49336)
S16_MAGIC = 0x50363153
FRAME = 960
IN_CH = 16
OUT_CH = 42
TONE_AMPLITUDE = 4000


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


def osc_decode_one(pkt):
    """Decode the first scalar numeric argument of one plain OSC message."""
    try:
        end = pkt.index(b"\x00")
        path = pkt[:end].decode(errors="replace")
        pos = (end + 4) & ~3
        end_tags = pkt.index(b"\x00", pos)
        tags = pkt[pos:end_tags].decode(errors="replace")
        pos = (end_tags + 4) & ~3
        if len(tags) < 2 or tags[0] != "," or pos + 4 > len(pkt):
            return None, None, None
        raw = pkt[pos:pos + 4]
        if tags[1] == "f":
            return path, struct.unpack(">f", raw)[0], "f"
        if tags[1] == "i":
            return path, struct.unpack(">i", raw)[0], "i"
    except (ValueError, struct.error):
        pass
    return None, None, None


def osc_write_verified(sock, path, value, timeout=5.0):
    """UDP OSC is lossy even in emulation: retry the write until the genuine X32
    firmware's own queryable state confirms it, rather than testing the AES50
    control plane with a command the console never consumed."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        sock.sendto(osc_msg(path, value), ("127.0.0.1", OSC_PORT))
        time.sleep(0.04)
        sock.sendto(osc_msg(path), ("127.0.0.1", OSC_PORT))
        query_end = time.time() + 0.35
        while time.time() < query_end:
            try:
                pkt, _ = sock.recvfrom(65535)
            except socket.timeout:
                continue
            got_path, got_value, _kind = osc_decode_one(pkt)
            if got_path == path and got_value is not None:
                if abs(float(got_value) - float(value)) < 0.01:
                    return True
        # meter subscription traffic shares this socket; keep draining/retrying
    raise RuntimeError(f"X32 firmware did not confirm OSC write {path}={value!r}")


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


def wait_for(pred, timeout, label):
    end = time.time() + timeout
    while time.time() < end:
        v = pred()
        if v:
            return v
        time.sleep(0.1)
    raise RuntimeError("timed out waiting for " + label)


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


def meter_peak(osc, seconds=0.8):
    end = time.time() + seconds
    best = 0.0
    while time.time() < end:
        osc.sendto(osc_msg("/xremote"), ("127.0.0.1", OSC_PORT))
        for blob in drain_meters(osc, 0.25):
            if blob:
                best = max(best, blob[0])
    return best


def midi_cc(cc, value):
    with socket.create_connection(("127.0.0.1", MIDI_PORT), timeout=2) as s:
        s.sendall(bytes([0xB0, cc, value]))


def s16_ctl(cmd):
    with socket.create_connection(("127.0.0.1", S16_CTL_PORT), timeout=2) as s:
        s.settimeout(0.4)
        s.sendall((cmd + "\n").encode())
        data = b""
        end = time.time() + 0.8
        while time.time() < end:
            try:
                part = s.recv(4096)
            except socket.timeout:
                break
            if not part:
                break
            data += part
            if data.count(b"\n") >= 2:
                break
    return data.decode(errors="replace")


class S16PcmClient(threading.Thread):
    def __init__(self):
        super().__init__(daemon=True, name="s16-firmware-pcm-test")
        self.stop_flag = threading.Event()
        self.blocks = queue.Queue()
        self.error = None
        self.tx_packets = 0
        self.rx_packets = 0

    def packet_input(self, seq):
        payload = bytearray()
        base = seq * FRAME
        for f in range(FRAME):
            t = (base + f) / 48000.0
            vals = [int(TONE_AMPLITUDE * math.sin(2.0 * math.pi * 1000.0 * t))] + [0] * 15
            for v in vals:
                payload += struct.pack("<h", v)
        return struct.pack("<IIII", S16_MAGIC, seq, FRAME, IN_CH) + payload

    def _run(self):
        s = socket.create_connection(("127.0.0.1", S16_PCM_PORT), timeout=2)
        s.settimeout(0.005)
        seq = 0
        buf = bytearray()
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
                vals = struct.unpack("<%dh" % (frames * ch), bytes(buf[16:16+n]))
                del buf[:16+n]
                self.blocks.put((rseq, frames, ch, vals))
                self.rx_packets += 1
            time.sleep(0.001)

    def run(self):
        try:
            self._run()
        except Exception as exc:
            self.error = exc

    def stop(self):
        self.stop_flag.set()
        self.join(timeout=2)


def drain_recent_blocks(pcm, seconds=0.35):
    end = time.time() + seconds
    newest = None
    while time.time() < end:
        try:
            newest = pcm.blocks.get(timeout=0.05)
        except queue.Empty:
            pass
    return newest


def main():
    for required in (ELF, SD_TEMPLATE, S16_FLASH):
        if not pathlib.Path(required).exists():
            raise RuntimeError("missing required input " + required)
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)
    # Use the template directly with QEMU snapshot mode: the console may write
    # its scene state during the test, but regression runs must not multiply
    # 128 MiB private copies for every iteration.
    sd = pathlib.Path(SD_TEMPLATE)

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
            "--aes50-control-osc", f"127.0.0.1:{OSC_PORT}",
        ], stdout=dsp_log, stderr=dsp_log)
        procs.append(dsp)
        wait_for(lambda: (WORK / "dsp.sock").exists(), 5, "dsp socket")

        env = dict(os.environ, X32_DSP_SOCK=str(WORK / "dsp.sock"))
        x32q = subprocess.Popen([
            QEMU, "-M", "imx25-pdk", "-kernel", ELF, "-display", "none",
            "-monitor", f"tcp:127.0.0.1:{MON_PORT},server,nowait",
            "-serial", f"file:{WORK / 'x32-serial.log'}",
            "-nic", f"user,hostfwd=udp::{OSC_PORT}-:10023",
            "-drive", f"if=sd,index=0,format=raw,snapshot=on,file={sd}",
            "-d", "guest_errors", "-D", str(WORK / "x32-qemu.log"), "-no-reboot",
        ], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        procs.append(x32q)

        s16 = subprocess.Popen([
            EMU, "s16-server",
            "--ctl", f"tcp:127.0.0.1:{S16_CTL_PORT}",
            "--pcm", f"tcp:127.0.0.1:{S16_PCM_PORT}",
            "--stats", str(WORK / "s16-stats.txt"),
            "--mode", "standard",
            "--aes50a-connect", f"tcp:127.0.0.1:{A50A_PORT}",
            "--fpga-bridge", str(WORK / "s16fpga.sock"),
            "--headamp-connect", f"tcp:127.0.0.1:{HEADAMP_PORT}",
        ], stdout=s16_log, stderr=s16_log)
        procs.append(s16)

        s16env = dict(os.environ, S16_FPGA_BRIDGE=str(WORK / "s16fpga.sock"))
        s16q = subprocess.Popen([
            QEMU, "-machine", "s16", "-kernel", S16_FLASH,
            "-serial", f"file:{WORK / 's16-console.log'}",
            "-serial", f"tcp:127.0.0.1:{HEADAMP_PORT},server=on,wait=off",
            "-serial", f"tcp:127.0.0.1:{MIDI_PORT},server=on,wait=off",
            "-display", "none", "-monitor", "none",
        ], env=s16env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        procs.append(s16q)

        def x32_booted():
            try:
                return "Board #13: EVALUATION" in (WORK / "x32-serial.log").read_text(errors="replace")
            except FileNotFoundError:
                return False
        wait_for(x32_booted, 45, "X32 firmware boot")

        def s16_booted():
            try:
                text = (WORK / "s16-console.log").read_text(errors="replace")
            except FileNotFoundError:
                return False
            return "Loading fpga done" in text and "Outputs:" in text
        wait_for(s16_booted, 10, "genuine S16 firmware boot")

        def linked():
            xs = read_stats(WORK / "dsp-stats.txt")
            ss = read_stats(WORK / "s16-stats.txt")
            return (xs.get("aes50a_connected") == "1" and ss.get("aes50a_connected") == "1" and
                    ss.get("fpga_connected") == "1" and ss.get("headamp_connected") == "1" and
                    int(ss.get("headamp_gain_commands", "0")) >= 16)
        wait_for(linked, 15, "AES50/QEMU firmware bridge/headamp link")

        pcm = S16PcmClient()
        pcm.start()
        time.sleep(0.4)
        if pcm.error:
            raise RuntimeError("PCM client failed: %r" % (pcm.error,))

        osc = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        osc.bind(("0.0.0.0", 0))
        osc.settimeout(0.15)
        # Verify fire-and-forget UDP routing writes as well as headamp writes:
        # otherwise a dropped datagram is indistinguishable from an AES50 audio failure.
        osc_write_verified(osc, "/config/routing/IN/1-8", 4)
        osc_write_verified(osc, "/config/routing/AES50A/1-8", 4)
        for pkt in (osc_msg("/xremote"), osc_msg("/meters", "/meters/1")):
            osc.sendto(pkt, ("127.0.0.1", OSC_PORT))
            time.sleep(0.08)

        base_meter = meter_peak(osc, 1.0)
        print("input meter peak at firmware default gain %.5f" % base_meter)

        before_cmds = int(read_stats(WORK / "s16-stats.txt").get("headamp_gain_commands", "0"))
        before_ctrl_rx = int(read_stats(WORK / "s16-stats.txt").get("fpga_ctrl_rx", "0"))
        # X32 OSC remote-headamp values are normalized over 145 generic
        # -12..+60 dB steps.  0.5 is quantized to +24 dB and is translated by
        # the native AES50 control plane to S16 hardware position 11 (+25 dB).
        osc_write_verified(osc, "/headamp/032/gain", 0.5)

        def osc_gain_reached_s16():
            ss = read_stats(WORK / "s16-stats.txt")
            return (int(ss.get("headamp_gain_commands", "0")) > before_cmds and
                    int(ss.get("fpga_ctrl_rx", "0")) > before_ctrl_rx)
        wait_for(osc_gain_reached_s16, 8, "X32 OSC headamp control reaching genuine S16 firmware")
        time.sleep(0.8)
        high_meter = meter_peak(osc, 1.0)
        after_cmds = int(read_stats(WORK / "s16-stats.txt").get("headamp_gain_commands", "0"))
        print("input meter peak after X32-OSC AES50 gain change %.5f (headamp commands %d->%d)" %
              (high_meter, before_cmds, after_cmds))

        mid_stats = read_stats(WORK / "s16-stats.txt")
        gain_indices = [int(x) for x in mid_stats.get("headamp_gain_indices", "").split(",") if x]
        print("firmware-decoded S16 ch1 gain index %s" % (gain_indices[0] if gain_indices else "missing"))

        before_phantom_cmds = after_cmds
        osc_write_verified(osc, "/headamp/032/phantom", 1)

        def phantom_reached_s16():
            ss = read_stats(WORK / "s16-stats.txt")
            return int(ss.get("headamp_gain_commands", "0")) > before_phantom_cmds
        wait_for(phantom_reached_s16, 8, "X32 OSC phantom control reaching genuine S16 firmware")
        ph_stats = read_stats(WORK / "s16-stats.txt")
        phantoms = [int(x) for x in ph_stats.get("headamp_phantoms", "").split(",") if x]
        after_phantom_cmds = int(ph_stats.get("headamp_gain_commands", "0"))
        print("firmware-decoded S16 ch1 phantom %s (headamp commands %d->%d)" %
              (phantoms[0] if phantoms else "missing", before_phantom_cmds, after_phantom_cmds))

        s16_ctl("disconnect a")
        wait_for(lambda: read_stats(WORK / "s16-stats.txt").get("aes50a_connected") == "0",
                 5, "AES50 disconnect")
        reconnect_ctrl_rx = int(read_stats(WORK / "s16-stats.txt").get("fpga_ctrl_rx", "0"))
        s16_ctl(f"connect a tcp:127.0.0.1:{A50A_PORT}")

        def reconnected_with_control():
            ss = read_stats(WORK / "s16-stats.txt")
            return (ss.get("aes50a_connected") == "1" and
                    int(ss.get("fpga_ctrl_rx", "0")) > reconnect_ctrl_rx)
        wait_for(reconnected_with_control, 10, "AES50 reconnect and control resynchronization")
        print("AES50 cable disconnect/reconnect control resynchronization passed")

        newest = None
        best_xlr = 0
        end = time.time() + 6
        while time.time() < end and best_xlr < 1500:
            blk = drain_recent_blocks(pcm, 0.35)
            if blk:
                newest = blk
                _, frames, ch, vals = blk
                best_xlr = max(best_xlr, max(map(abs, vals[0::ch])))
        print("S16 XLR1 output peak %d" % best_xlr)

        ss = read_stats(WORK / "s16-stats.txt")
        xs = read_stats(WORK / "dsp-stats.txt")
        ratio = high_meter / max(base_meter, 1e-9)
        checks = [
            (base_meter > 0.025, "firmware-controlled S16 input reached X32 meter"),
            (after_cmds > before_cmds, "genuine MCU emitted a new headamp gain command from X32 OSC control"),
            (high_meter > base_meter * 1.25, "firmware gain command changed AES50 audio level (ratio %.2f)" % ratio),
            (best_xlr > 1500, "X32 AES50 output returned to S16 XLR output"),
            (ss.get("fpga_connected") == "1", "QEMU FPGA bridge connected"),
            (int(ss.get("fpga_ctrl_tx", "0")) > 0, "genuine firmware emitted AES50 control packets"),
            (int(ss.get("fpga_ctrl_rx", "0")) > 0, "genuine firmware received X32 AES50 control packets"),
            (len(gain_indices) >= 1 and gain_indices[0] == 11, "X32 OSC normalized gain mapped to S16 hardware index 11"),
            (len(phantoms) >= 1 and phantoms[0] == 1, "X32 OSC phantom reached genuine headamp frame"),
            (int(xs.get("aes50a_ctrl_tx", "0")) > 0, "native X32 control plane emitted AES50 control packets"),
            (int(xs.get("aes50a_ctrl_headamp_tx", "0")) > 0, "native X32 control plane emitted headamp packets"),
            (int(xs.get("aes50a_ctrl_osc_replies", "0")) > 0, "native X32 control plane received OSC headamp state"),
            (xs.get("aes50a_connected") == "1" and ss.get("aes50a_connected") == "1", "AES50 link active"),
            (pcm.error is None, "PCM client stayed healthy"),
        ]
        failed = False
        for ok, label in checks:
            print("%s %s" % ("PASS" if ok else "FAIL", label))
            failed |= not ok
        print("stats s16 fpga_msgs=%s ctrl_tx=%s headamp_cmds=%s; x32 aes rx=%s tx=%s" %
              (ss.get("fpga_rx_messages"), ss.get("fpga_ctrl_tx"), ss.get("headamp_gain_commands"),
               xs.get("aes50a_rx_frames"), xs.get("aes50a_tx_frames")))
        if failed:
            print("--- s16 console ---")
            print((WORK / "s16-console.log").read_text(errors="replace")[-2000:])
            print("--- s16 log ---")
            print((WORK / "s16.log").read_text(errors="replace")[-2000:])
            return 1
        print("PASS: genuine S16 MCU firmware obeys X32 OSC AES50 control and native audio end-to-end")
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
