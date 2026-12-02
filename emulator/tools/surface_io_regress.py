#!/usr/bin/env python3
"""Regression: bidirectional physical Surface MCU bus (UART2, 0x43F94000).

Boots live QEMU with `X32_SURFACE_SOCK`, connects a virtual surface MCU client
over UNIX domain socket, captures real ARM -> Surface UART2 0xFE-framed TX
packets (motor faders / LEDs / scribble strips), injects authentic Surface ->
ARM fader move ('f') and Mute button ('b') packets on `board_id=4` (fader_l),
and verifies via OSC readback that `dcpapp.bin` updates `/ch/01/mix/fader`
and `/ch/01/mix/on`.
"""
import os
import pathlib
import socket
import struct
import subprocess
import sys
import threading
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
_DEFAULT_QEMU = "/root/qemu/build/qemu-system-arm"
if not pathlib.Path(_DEFAULT_QEMU).exists() and (
        pathlib.Path.home() / "qemu/build/qemu-system-arm").exists():
    _DEFAULT_QEMU = str(pathlib.Path.home() / "qemu/build/qemu-system-arm")
QEMU = os.environ.get("QEMU", _DEFAULT_QEMU)
ELF = os.environ.get("ELF", str(ROOT / "run4" / "dcpapp.elf"))
SD = os.environ.get("SD", str(ROOT / "run" / "sd_core.img"))
WORK = pathlib.Path(os.environ.get("WORK", "/tmp/x32-surface-io-regress"))
OSC_PORT = int(os.environ.get("OSC_PORT", "10041"))
MON_PORT = int(os.environ.get("MON_PORT", "4621"))
SECS = int(os.environ.get("SECS", "55"))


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
        return None
    except Exception:
        return None
    finally:
        s.close()


def encode_uart2_frame(board_id, cmd, subcmd, payload=b""):
    out = bytearray([0xFE, 0x80 | (board_id & 0x0F)])
    acc = (0xFE - (board_id & 0x0F) - cmd - subcmd - len(payload))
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


def parse_uart2_frames(stream_bytes):
    frames = []
    in_frame = False
    esc = False
    buf = bytearray()
    for b in stream_bytes:
        if b == 0xFE and not esc:
            esc = True
            continue
        if esc:
            esc = False
            if b == 0xFF:
                if in_frame:
                    buf.append(0xFE)
            elif b & 0x80:
                in_frame = True
                buf = bytearray([b & 0x0F])
            else:
                if in_frame and len(buf) >= 3:
                    frames.append((buf[0], buf[1], buf[2], bytes(buf[3:])))
                in_frame = False
                buf.clear()
            continue
        if in_frame:
            buf.append(b)
    return frames


def main():
    WORK.mkdir(parents=True, exist_ok=True)
    sock_path = WORK / "surface.sock"
    serial = WORK / "serial.log"
    log = WORK / "qemu.log"
    for f in (sock_path, serial, log):
        f.unlink(missing_ok=True)

    env = dict(os.environ, X32_SURFACE_SOCK=str(sock_path))
    cmd = [
        QEMU, "-M", "imx25-pdk", "-kernel", ELF, "-display", "none",
        "-monitor", f"tcp:127.0.0.1:{MON_PORT},server,nowait",
        "-serial", "file:" + str(serial),
        "-nic", f"user,hostfwd=udp::{OSC_PORT}-:10023",
        "-drive", f"if=sd,index=0,format=raw,file={SD}",
        "-d", "guest_errors,unimp", "-D", str(log), "-no-reboot",
    ]
    p = subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)

    surf = None
    rx_raw = bytearray()
    stop_rx = threading.Event()
    rx_lock = threading.Lock()

    def reader_fn(s):
        s.settimeout(0.2)
        while not stop_rx.is_set():
            try:
                d = s.recv(4096)
                if not d:
                    break
                with rx_lock:
                    rx_raw.extend(d)
            except socket.timeout:
                continue
            except OSError:
                break

    rx_thread = None
    booted = False
    try:
        t0 = time.time()
        while time.time() - t0 < SECS:
            if sock_path.exists() and surf is None:
                try:
                    surf = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                    surf.connect(str(sock_path))
                    rx_thread = threading.Thread(target=reader_fn, args=(surf,),
                                                 daemon=True)
                    rx_thread.start()
                except OSError:
                    surf.close()
                    surf = None
            if serial.exists() and "Board #13: EVALUATION" in serial.read_text(
                    errors="replace"):
                booted = True
                break
            time.sleep(0.2)
        if not booted:
            raise RuntimeError("QEMU guest failed to boot within %ds" % SECS)
        if surf is None:
            raise RuntimeError("surface.sock was never created/connected")

        # Baseline state via OSC
        osc_rw("/ch/01/mix/on", 1)
        osc_rw("/ch/01/mix/fader", 0.75)
        f0 = osc_rw("/ch/01/mix/fader")
        on0 = osc_rw("/ch/01/mix/on")
        print(f"Baseline OSC: fader={f0} on={on0}", flush=True)

        # 1. Inject physical fader 1 move on board_id=4 (fader_l), subcmd=0, ~ -20 dB ADC (~0x0180)
        # Payload is 16-bit LE position for faders subcmd..subcmd+k
        adc_target = 0x0180
        fader_pkt = encode_uart2_frame(4, 0x66, 0x00,
                                       struct.pack("<H", adc_target))
        surf.sendall(fader_pkt)
        f1 = f0
        for _ in range(15):
            time.sleep(0.15)
            f1 = osc_rw("/ch/01/mix/fader")
            if f1 is not None and f0 is not None and abs(f1 - f0) > 0.05:
                break
        print(f"After UART2 fader move: fader={f1}", flush=True)

        # 2. Find CH1 Mute button code on board_id=4 (row bases 0x20, 0x30, 0x40; strip 0)
        on1 = on0
        mute_code = None
        for code in (0x40, 0x30, 0x20):
            surf.sendall(encode_uart2_frame(4, 0x62, 0x80, bytes([0x80 | code])))
            time.sleep(0.05)
            surf.sendall(encode_uart2_frame(4, 0x62, 0x80, bytes([code])))
            for _ in range(8):
                time.sleep(0.1)
                v = osc_rw("/ch/01/mix/on")
                if v is not None and on0 is not None and v != on0:
                    on1 = v
                    mute_code = code
                    break
            if mute_code is not None:
                break
        print(f"After UART2 button (code={mute_code}): on={on1}", flush=True)
        time.sleep(0.5)
    finally:
        stop_rx.set()
        if rx_thread is not None:
            rx_thread.join(timeout=2)
        if surf is not None:
            surf.close()
        p.terminate()
        p.wait(timeout=10)

    with rx_lock:
        raw_copy = bytes(rx_raw)
    frames = parse_uart2_frames(raw_copy)
    cmds = sorted(set(chr(c) if 32 <= c < 127 else f"0x{c:02x}" for _, c, _, _ in frames))
    print(f"ARM -> Surface TX: {len(raw_copy)} bytes, {len(frames)} frames, cmds={cmds}")

    checks = [
        (booted, "Guest booted to Board #13 with X32_SURFACE_SOCK"),
        (len(frames) > 0, "ARM emitted real 0xFE-framed UART2 TX frames"),
        (f0 is not None and f1 is not None and abs(f1 - f0) > 0.1,
         f"Physical UART2 fader move changed /ch/01/mix/fader ({f0} -> {f1})"),
        (mute_code is not None and on0 == 1 and on1 == 0,
         f"Physical UART2 Mute button (code=0x{mute_code or 0:02x}) toggled /ch/01/mix/on ({on0} -> {on1})"),
    ]
    for ok, label in checks:
        print("%s %s" % ("PASS" if ok else "FAIL", label))
    if not all(ok for ok, _ in checks):
        return 1
    print("PASS: Bidirectional UART2 physical surface MCU bus verified")
    return 0


if __name__ == "__main__":
    sys.exit(main())
