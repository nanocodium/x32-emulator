#!/usr/bin/env python3
"""Native regression for two functional S16 audio fabrics in an AES50 daisy chain.

The upstream unit connects its AES50-A uplink to a small protocol-faithful fake
console endpoint and listens on AES50-B.  The downstream unit connects AES50-A
to that upstream B socket.  The test proves downstream local input 1 reaches the
fake console on AES50 channel 17 and that fake-console return channel 9 reaches
 downstream XLR output 1 when the downstream unit is in OUT+8 mode.
"""
import math
import os
import pathlib
import queue
import shutil
import socket
import struct
import subprocess
import threading
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
EMU = os.environ.get("X32EMU", str(ROOT / "build" / "x32emu"))
WORK = pathlib.Path(os.environ.get("WORK", "/tmp/x32-s16-daisy-regress"))
FRAME = 960
S16_MAGIC = 0x50363153
A50_MAGIC = 0x41353056
A50_VERSION = 1
A50_FRAMES = 6
A50_CH = 48
A50_HDR = 32
A50_AUDIO = A50_FRAMES * A50_CH * 4


def free_port(start):
    for port in range(start, start + 500):
        with socket.socket() as s:
            try:
                s.bind(("127.0.0.1", port))
                return port
            except OSError:
                pass
    raise RuntimeError("no free port")


def ctl(port, cmd, timeout=2.0):
    with socket.create_connection(("127.0.0.1", port), timeout=timeout) as s:
        s.settimeout(0.3)
        s.sendall(cmd.encode() + b"\n")
        data = b""
        end = time.time() + timeout
        while time.time() < end:
            try:
                part = s.recv(4096)
            except socket.timeout:
                continue
            if not part:
                break
            data += part
            if data.count(b"\n") >= 2:
                break
    if b"OK" not in data:
        raise RuntimeError(f"control command {cmd!r} failed: {data!r}")


def input_packet(seq, amp=12000):
    payload = bytearray()
    base = seq * FRAME
    for f in range(FRAME):
        t = (base + f) / 48000.0
        vals = [int(amp * math.sin(2.0 * math.pi * 1000.0 * t))] + [0] * 15
        payload += struct.pack("<16h", *vals)
    return struct.pack("<IIII", S16_MAGIC, seq, FRAME, 16) + payload


class PcmClient(threading.Thread):
    def __init__(self, port):
        super().__init__(daemon=True)
        self.port = port
        self.stop_flag = threading.Event()
        self.blocks = queue.Queue()
        self.error = None

    def run(self):
        try:
            self._run()
        except Exception as exc:
            self.error = exc

    def _run(self):
        with socket.create_connection(("127.0.0.1", self.port), timeout=2) as s:
            s.settimeout(0.005)
            seq = 0
            buf = bytearray()
            next_tx = time.monotonic()
            while not self.stop_flag.is_set():
                now = time.monotonic()
                if now >= next_tx:
                    s.sendall(input_packet(seq))
                    seq += 1
                    next_tx = now + FRAME / 48000.0
                try:
                    data = s.recv(65536)
                    if not data:
                        raise EOFError("PCM closed")
                    buf += data
                except socket.timeout:
                    pass
                while len(buf) >= 16:
                    magic, rseq, frames, ch = struct.unpack("<IIII", buf[:16])
                    if magic != S16_MAGIC:
                        raise RuntimeError(f"bad pcm magic {magic:08x}")
                    n = frames * ch * 2
                    if len(buf) < 16 + n:
                        break
                    vals = struct.unpack("<%dh" % (frames * ch), bytes(buf[16:16+n]))
                    del buf[:16+n]
                    self.blocks.put((rseq, frames, ch, vals))
                time.sleep(0.001)

    def stop(self):
        self.stop_flag.set()
        self.join(timeout=2)


class FakeConsoleAes50(threading.Thread):
    def __init__(self, port):
        super().__init__(daemon=True)
        self.port = port
        self.ready = threading.Event()
        self.stop_flag = threading.Event()
        self.error = None
        self.ch17_peak = 0.0
        self.rx_packets = 0
        self.tx_packets = 0

    def run(self):
        try:
            self._run()
        except Exception as exc:
            self.error = exc

    @staticmethod
    def packet(seq, sample0):
        raw = bytearray(struct.pack("<IHHIIIIII", A50_MAGIC, A50_VERSION, 1, seq, A50_FRAMES, 48000, 0, A50_CH, 0))
        for f in range(A50_FRAMES):
            t = (sample0 + f) / 48000.0
            tone = int(0.45 * math.sin(2.0 * math.pi * 1000.0 * t) * 2147483648.0)
            for ch in range(A50_CH):
                raw += struct.pack("<i", tone if ch == 8 else 0)
        return bytes(raw)

    def sender(self, conn):
        seq = 0
        sample0 = 0
        next_tx = time.monotonic()
        while not self.stop_flag.is_set():
            now = time.monotonic()
            if now < next_tx:
                time.sleep(min(0.0005, next_tx - now))
                continue
            conn.sendall(self.packet(seq, sample0))
            seq += 1
            sample0 += A50_FRAMES
            self.tx_packets += 1
            next_tx += A50_FRAMES / 48000.0
            if next_tx < now - 0.02:
                next_tx = now

    def _run(self):
        with socket.socket() as listener:
            listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            listener.bind(("127.0.0.1", self.port))
            listener.listen(1)
            listener.settimeout(0.2)
            self.ready.set()
            conn = None
            while conn is None and not self.stop_flag.is_set():
                try:
                    conn, _ = listener.accept()
                except socket.timeout:
                    pass
            if conn is None:
                return
            with conn:
                conn.settimeout(0.2)
                send_thread = threading.Thread(target=self.sender, args=(conn,), daemon=True)
                send_thread.start()
                buf = bytearray()
                while not self.stop_flag.is_set():
                    try:
                        data = conn.recv(65536)
                        if not data:
                            break
                        buf += data
                    except socket.timeout:
                        pass
                    while len(buf) >= A50_HDR + A50_AUDIO:
                        magic, version, typ, seq, frames, rate, aux_len, ch, _ = struct.unpack("<IHHIIIIII", buf[:A50_HDR])
                        if magic != A50_MAGIC or version != A50_VERSION or typ != 1 or frames != A50_FRAMES or ch != A50_CH:
                            raise RuntimeError("bad AES50 frame header")
                        total = A50_HDR + A50_AUDIO + aux_len
                        if len(buf) < total:
                            break
                        vals = struct.unpack("<%di" % (A50_FRAMES * A50_CH), buf[A50_HDR:A50_HDR+A50_AUDIO])
                        for f in range(A50_FRAMES):
                            self.ch17_peak = max(self.ch17_peak, abs(vals[f * A50_CH + 16]) / 2147483648.0)
                        self.rx_packets += 1
                        del buf[:total]
                self.stop_flag.set()
                send_thread.join(timeout=1)

    def stop(self):
        self.stop_flag.set()
        self.join(timeout=2)


def wait_for(pred, timeout, label):
    end = time.time() + timeout
    while time.time() < end:
        value = pred()
        if value:
            return value
        time.sleep(0.05)
    raise RuntimeError("timeout waiting for " + label)


def read_stats(path):
    try:
        return dict(line.split("=", 1) for line in path.read_text().splitlines() if "=" in line)
    except FileNotFoundError:
        return {}


def main():
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)
    fake_port = free_port(49600)
    up_ctl = free_port(49620)
    up_pcm = free_port(49640)
    up_b = free_port(49660)
    down_ctl = free_port(49680)
    down_pcm = free_port(49700)
    fake = FakeConsoleAes50(fake_port)
    fake.start()
    assert fake.ready.wait(2)
    procs = []
    logs = []
    pcm = None
    try:
        for name, args in (
            ("upstream", [
                EMU, "s16-server", "--ctl", f"tcp:127.0.0.1:{up_ctl}", "--pcm", f"tcp:127.0.0.1:{up_pcm}",
                "--stats", str(WORK / "up-stats.txt"), "--mode", "standard",
                "--aes50a-connect", f"tcp:127.0.0.1:{fake_port}", "--aes50b", f"tcp:127.0.0.1:{up_b}",
            ]),
            ("downstream", [
                EMU, "s16-server", "--ctl", f"tcp:127.0.0.1:{down_ctl}", "--pcm", f"tcp:127.0.0.1:{down_pcm}",
                "--stats", str(WORK / "down-stats.txt"), "--mode", "out+8",
                "--aes50a-connect", f"tcp:127.0.0.1:{up_b}",
            ]),
        ):
            log = open(WORK / f"{name}.log", "wb")
            logs.append(log)
            procs.append(subprocess.Popen(args, stdout=log, stderr=log))
        time.sleep(0.5)
        for p in procs:
            if p.poll() is not None:
                raise RuntimeError(f"s16-server exited early: {(WORK / 'upstream.log').read_text(errors='replace')} / {(WORK / 'downstream.log').read_text(errors='replace')}")
        ctl(down_ctl, "mode out+8")
        pcm = PcmClient(down_pcm)
        pcm.start()
        wait_for(lambda: fake.rx_packets > 50, 5, "upstream AES50 frames")
        wait_for(lambda: fake.ch17_peak > 0.08, 6, "downstream input forwarded to console channel 17")

        newest = None
        end = time.time() + 4
        while time.time() < end:
            try:
                newest = pcm.blocks.get(timeout=0.1)
            except queue.Empty:
                pass
            if newest:
                vals = newest[3]
                peak = max(abs(vals[f * 42 + 0]) / 32768.0 for f in range(40, 120))
                if peak > 0.15:
                    break
        else:
            raise RuntimeError("no downstream PCM output frames")
        vals = newest[3]
        xlr1_peak = max(abs(vals[f * 42 + 0]) / 32768.0 for f in range(FRAME))
        if xlr1_peak < 0.15:
            raise RuntimeError(f"return channel did not reach downstream XLR1 (peak {xlr1_peak:.3f})")
        up = read_stats(WORK / "up-stats.txt")
        down = read_stats(WORK / "down-stats.txt")
        print(f"downstream input forwarded to console AES50 ch17 peak {fake.ch17_peak:.3f}")
        print(f"fake console return ch9 reached downstream XLR1 peak {xlr1_peak:.3f}")
        print("upstream stats", {k: up.get(k) for k in ("aes50a_connected", "aes50b_connected", "aes50a_rx_frames", "aes50b_rx_frames")})
        print("downstream stats", {k: down.get(k) for k in ("aes50a_connected", "aes50a_rx_frames", "pcm_connected")})
        print("PASS: two S16 units carry bidirectional audio through an AES50 daisy chain")
        return 0
    finally:
        if pcm:
            pcm.stop()
        fake.stop()
        for p in procs:
            p.terminate()
        for p in procs:
            try:
                p.wait(timeout=2)
            except subprocess.TimeoutExpired:
                p.kill()
        for log in logs:
            log.close()


if __name__ == "__main__":
    raise SystemExit(main())
