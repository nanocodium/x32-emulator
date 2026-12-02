#!/usr/bin/env python3
"""Round 2: verify encoder candidates (headamp gain, mlevel, send, bus, eq)."""
import sys
sys.path.insert(0, "/mnt/d/x32/emulator/tools")
from bridge_smoke import ask, msg, decode
import time

addrs = ["/headamp/000/gain", "/headamp/000/phantom", "/ch/01/mix/mlevel",
         "/ch/01/mix/01", "/ch/01/mix/01/level", "/bus/01/mix/fader",
         "/bus/01/mix/on", "/ch/01/eq/1/g", "/ch/02/mix/fader",
         "/main/st/mix/pan"]
for a in addrs:
    print("%-22s <- %s" % (a, decode(ask(msg(a)))), flush=True)
    time.sleep(0.2)
