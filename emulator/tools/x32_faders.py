#!/usr/bin/env python3
"""X32 virtual faders + encoders (Windows side).

Talks to emulator/tools/osc_bridge.py over TCP (default 127.0.0.1:10024),
which forwards OSC to the QEMU-hosted X32 guest (UDP 10023). All addresses
below were verified live against firmware 4.13 in the emulator:
  faders  /ch/NN/mix/fader (float 0..1), /main/st/mix/fader, /bus/01/mix/fader
  buttons /ch/NN/mix/on|st (int), /main/st/mix/on, /bus/01/mix/on,
          /headamp/NNN/phantom (int), /ch/NN/mix/01 (send on, int)
  encoders /headamp/NNN/gain (float 0..1, CHn -> N=n-1), /ch/NN/mix/pan,
          /ch/NN/mix/mlevel, /ch/NN/eq/1/g, /ch/NN/mix/01/level (all 0..1),
          /ch/NN/config/source (int 0..2)
Usage:  python emulator/tools/x32_faders.py
"""
import socket
import struct
import threading
import time
import tkinter as tk
from tkinter import ttk

BRIDGE_HOST = "127.0.0.1"
BRIDGE_PORT = 10024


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


def recvall(c, n):
    buf = b""
    while len(buf) < n:
        d = c.recv(n - len(buf))
        if not d:
            return None
        buf += d
    return buf


def bridge_roundtrip(payload, host, port, timeout=2.5):
    """Send one OSC datagram, return first reply bytes, b'' on no-reply."""
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.settimeout(timeout)
    try:
        s.connect((host, port))
        s.sendall(struct.pack(">I", len(payload)) + payload)
        hdr = recvall(s, 4)
        if hdr is None:
            return None
        (n,) = struct.unpack(">I", hdr)
        if n == 0xFFFFFFFF:
            return b""
        return recvall(s, n)
    except OSError:
        return None
    finally:
        try:
            s.close()
        except OSError:
            pass


def osc_decode(data):
    if data is None:
        return "ERR: bridge unreachable"
    if data == b"":
        return "NO REPLY (no handler?)"
    if not data.startswith(b"/"):
        return repr(data[:80])
    try:
        end = data.index(b"\x00")
        a = data[:end].decode()
        rest = data[(end + 4) & ~3:]
        te = rest.index(b"\x00")
        tags = rest[:te].decode()
        body = rest[(te + 4) & ~3:]
        vals = []
        for t in tags[1:]:
            if t == "s":
                e = body.index(b"\x00")
                vals.append(body[:e].decode())
                body = body[(e + 4) & ~3:]
            elif t == "f":
                vals.append(round(struct.unpack(">f", body[:4])[0], 4))
                body = body[4:]
            elif t == "i":
                vals.append(struct.unpack(">i", body[:4])[0])
                body = body[4:]
            else:
                break
        return "%s %s" % (a, vals)
    except Exception as e:
        return "raw=%r (%s)" % (data[:60], e)


class App:
    def __init__(self, root):
        self.root = root
        root.title("X32 virtual faders + encoders")
        self.host = tk.StringVar(value=BRIDGE_HOST)
        self.port = tk.IntVar(value=BRIDGE_PORT)
        self.status = tk.StringVar(value="not connected")
        self.logline = tk.StringVar(value="...")
        self._last_send = {}
        self.selch = tk.IntVar(value=1)

        top = ttk.Frame(root, padding=6)
        top.pack(fill="x")
        ttk.Label(top, text="Bridge").pack(side="left")
        ttk.Entry(top, textvariable=self.host, width=12).pack(side="left")
        ttk.Entry(top, textvariable=self.port, width=7).pack(side="left")
        ttk.Button(top, text="Test (/xinfo)",
                   command=self.test).pack(side="left", padx=4)
        ttk.Label(top, textvariable=self.status).pack(side="left", padx=6)
        ttk.Button(top, text="Refresh all",
                   command=self.refresh_all).pack(side="right")

        strips = ttk.Frame(root, padding=6)
        strips.pack(fill="both", expand=True)
        self.ch = {}
        for i in range(1, 9):
            self.ch[i] = self.channel_strip(strips, i)
        self.main = self.fader_strip(strips, "MAIN", "/main/st/mix/fader",
                                     "/main/st/mix/on", None)
        self.bus = self.fader_strip(strips, "BUS1", "/bus/01/mix/fader",
                                    "/bus/01/mix/on", None)
        self._bystrip = {s["fader"]: s for s in
                         list(self.ch.values()) + [self.main, self.bus]}

        enc = ttk.LabelFrame(root, text="Encoders (selected channel)",
                             padding=6)
        enc.pack(fill="x", padx=6, pady=4)
        ttk.Label(enc, text="CH").pack(side="left")
        ttk.OptionMenu(enc, self.selch, 1,
                       *[i for i in range(1, 9)]).pack(side="left")
        self.enc = {}
        self.enc["gain"] = self.encoder(
            enc, "Gain", lambda: self.headamp(self.selch.get(), "gain"),
            lambda v: self.send(self.headamp(self.selch.get(), "gain"),
                               v / 100.0))
        self.enc["pan"] = self.encoder(
            enc, "Pan", lambda: "/ch/%02d/mix/pan" % self.selch.get(),
            lambda v: self.send("/ch/%02d/mix/pan" % self.selch.get(),
                               v / 100.0))
        self.enc["mlevel"] = self.encoder(
            enc, "MonoLvl", lambda: "/ch/%02d/mix/mlevel" % self.selch.get(),
            lambda v: self.send("/ch/%02d/mix/mlevel" % self.selch.get(),
                               v / 100.0))
        self.enc["eq1g"] = self.encoder(
            enc, "EQ1-G", lambda: "/ch/%02d/eq/1/g" % self.selch.get(),
            lambda v: self.send("/ch/%02d/eq/1/g" % self.selch.get(),
                               v / 100.0))
        self.enc["send1"] = self.encoder(
            enc, "Send1", lambda: "/ch/%02d/mix/01/level" % self.selch.get(),
            lambda v: self.send("/ch/%02d/mix/01/level" % self.selch.get(),
                               v / 100.0))
        misc = ttk.Frame(enc)
        misc.pack(side="left", padx=8)
        self.srcvar = tk.IntVar(value=1)
        ttk.Label(misc, text="Source").pack()
        ttk.Spinbox(misc, from_=0, to=2, width=4, textvariable=self.srcvar,
                    command=self.send_source).pack()
        self.phvar = tk.IntVar(value=0)
        ttk.Checkbutton(misc, text="+48V", variable=self.phvar,
                        command=self.send_phantom).pack()
        self.send1var = tk.IntVar(value=1)
        ttk.Checkbutton(misc, text="Send1 ON", variable=self.send1var,
                        command=self.send_send1on).pack()

        ttk.Label(root, textvariable=self.logline,
                  wraplength=900).pack(fill="x", padx=6, pady=4)

    @staticmethod
    def headamp(ch, leaf):
        return "/headamp/%03d/%s" % (ch - 1, leaf)

    # ---- widgets ----
    def fader_strip(self, parent, name, fader_addr, on_addr, st_addr):
        f = ttk.LabelFrame(parent, text=name, padding=4)
        f.pack(side="left", padx=3, fill="y")
        sc = tk.Scale(f, from_=1000, to=0, length=220, showvalue=False,
                      command=lambda v, fa=fader_addr: self.fader_moved(fa, v))
        sc.pack()
        sc.bind("<ButtonRelease-1>",
                lambda e, fa=fader_addr, s=sc: self.fader_moved(fa, s.get(),
                                                               force=True))
        val = tk.StringVar(value="0.000")
        ttk.Label(f, textvariable=val, width=7).pack()
        onv, stv = tk.IntVar(value=1), tk.IntVar(value=1)
        if on_addr:
            ttk.Checkbutton(f, text="ON", variable=onv,
                            command=lambda: self.send(
                                on_addr, onv.get())).pack()
        if st_addr:
            ttk.Checkbutton(f, text="ST", variable=stv,
                            command=lambda: self.send(
                                st_addr, stv.get())).pack()
        return {"scale": sc, "val": val, "on": onv, "st": stv,
                "fader": fader_addr, "on_addr": on_addr, "st_addr": st_addr}

    def channel_strip(self, parent, i):
        return self.fader_strip(parent, "CH%d" % i, "/ch/%02d/mix/fader" % i,
                                "/ch/%02d/mix/on" % i, "/ch/%02d/mix/st" % i)

    def encoder(self, parent, name, addr_fn, send_fn):
        f = ttk.Frame(parent)
        f.pack(side="left", padx=6)
        ttk.Label(f, text=name).pack()
        sc = tk.Scale(f, from_=0, to=100, orient="horizontal", length=110,
                      showvalue=False, command=lambda v: self.enc_moved(
                          name, send_fn, v))
        sc.set(50)
        sc.pack()
        sc.bind("<ButtonRelease-1>",
                lambda e: self.enc_moved(name, send_fn, sc.get(), force=True))
        val = tk.StringVar(value="50")
        ttk.Label(f, textvariable=val, width=5).pack()
        return {"scale": sc, "val": val, "addr_fn": addr_fn}

    # ---- net ----
    def send(self, addr, *args):
        h, p = self.host.get(), self.port.get()
        desc = "%s %s" % (addr, list(args))

        def go():
            r = bridge_roundtrip(osc_msg(addr, *args), h, p)
            self.root.after(0, lambda: self.note(desc, r))
        threading.Thread(target=go, daemon=True).start()

    def note(self, desc, reply):
        self.logline.set("%s -> %s" % (desc, osc_decode(reply)))
        if reply is None:
            self.status.set("BRIDGE DOWN")

    def fader_moved(self, addr, v, force=False):
        now = time.time()
        if not force and now - self._last_send.get(addr, 0) < 0.1:
            return
        self._last_send[addr] = now
        strip = self._bystrip.get(addr)
        if strip is not None:
            strip["val"].set("%.3f" % (int(v) / 1000.0))
        self.send(addr, int(v) / 1000.0)

    def enc_moved(self, name, send_fn, v, force=False):
        key = ("enc", name)
        now = time.time()
        if not force and now - self._last_send.get(key, 0) < 0.1:
            return
        self._last_send[key] = now
        if name in self.enc:
            self.enc[name]["val"].set("%d" % int(v))
        send_fn(int(v))

    def send_source(self):
        self.send("/ch/%02d/config/source" % self.selch.get(),
                  self.srcvar.get())

    def send_phantom(self):
        self.send(self.headamp(self.selch.get(), "phantom"), self.phvar.get())

    def send_send1on(self):
        self.send("/ch/%02d/mix/01" % self.selch.get(), self.send1var.get())

    def test(self):
        def go():
            r = bridge_roundtrip(osc_msg("/xinfo"), self.host.get(),
                                 self.port.get())
            self.root.after(0, lambda: self.status.set(
                "OK: %s" % osc_decode(r) if r else "BRIDGE DOWN"))
        threading.Thread(target=go, daemon=True).start()

    # ---- refresh ----
    def refresh_all(self):
        def go():
            ok = True
            jobs = []
            for i in range(1, 9):
                jobs.append(("ch%d" % i, "/ch/%02d/mix/fader" % i, "f"))
                jobs.append(("ch%d.on" % i, "/ch/%02d/mix/on" % i, "i"))
                jobs.append(("ch%d.st" % i, "/ch/%02d/mix/st" % i, "i"))
            jobs += [("main", "/main/st/mix/fader", "f"),
                     ("main.on", "/main/st/mix/on", "i"),
                     ("bus", "/bus/01/mix/fader", "f"),
                     ("bus.on", "/bus/01/mix/on", "i")]
            for key, addr, typ in jobs:
                r = bridge_roundtrip(osc_msg(addr), self.host.get(),
                                     self.port.get())
                v = self.parse_first(r)
                if v is None:
                    ok = False
                    continue
                self.root.after(0, lambda k=key, v=v, t=typ: self.apply(k, v,
                                                                       t))
            for name, e in self.enc.items():
                r = bridge_roundtrip(osc_msg(e["addr_fn"]()), self.host.get(),
                                     self.port.get())
                v = self.parse_first(r)
                if v is None:
                    continue
                self.root.after(0, lambda n=name, v=v: self.apply_enc(n, v))
            r = bridge_roundtrip(
                osc_msg("/ch/%02d/config/source" % self.selch.get()),
                self.host.get(), self.port.get())
            v = self.parse_first(r)
            if v is not None:
                self.root.after(0, lambda: self.srcvar.set(int(v)))
            self.root.after(0, lambda: self.status.set(
                "refreshed" if ok else "refreshed (some NO REPLY)"))
        threading.Thread(target=go, daemon=True).start()

    @staticmethod
    def parse_first(data):
        if not data or not data.startswith(b"/"):
            return None
        try:
            end = data.index(b"\x00")
            rest = data[(end + 4) & ~3:]
            te = rest.index(b"\x00")
            tags = rest[:te].decode()
            body = rest[(te + 4) & ~3:]
            if len(tags) < 2:
                return None
            if tags[1] == "f":
                return struct.unpack(">f", body[:4])[0]
            if tags[1] == "i":
                return struct.unpack(">i", body[:4])[0]
            if tags[1] == "s":
                return body[:body.index(b"\x00")].decode()
        except Exception:
            return None
        return None

    def apply(self, key, v, typ):
        if key in ("main", "bus"):
            tgt = self.main if key == "main" else self.bus
            if typ == "f":
                tgt["scale"].set(int(float(v) * 1000))
                tgt["val"].set("%.3f" % float(v))
        elif key.endswith(".on") or key.endswith(".st"):
            base, leaf = key.rsplit(".", 1)
            tgt = (self.main if base == "main" else
                   self.bus if base == "bus" else self.ch[int(base[2:])])
            tgt["on" if leaf == "on" else "st"].set(int(v))
        else:
            i = int(key[2:])
            tgt = self.ch[i]
            tgt["scale"].set(int(float(v) * 1000))
            tgt["val"].set("%.3f" % float(v))

    def apply_enc(self, name, v):
        e = self.enc[name]
        e["scale"].set(int(float(v) * 100))
        e["val"].set("%d" % int(float(v) * 100))


if __name__ == "__main__":
    root = tk.Tk()
    App(root)
    root.mainloop()
