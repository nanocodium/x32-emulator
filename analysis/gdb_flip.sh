#!/bin/sh
# Observe builder while triggering source-select flips + scene re-apply.
# QEMU must already run with -gdb (use qbg.sh first).
cd /mnt/d/x32/emulator/tools || exit 1
python3 gdb_builder.py 100 > /mnt/d/x32/analysis/gdb_flip_out.txt 2>&1 &
GDBPID=$!
sleep 8
python3 - <<'EOF'
import socket, struct, time
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("0.0.0.0", 0)); s.settimeout(2.0)
def pad4(b): return b + b"\x00" * ((4 - len(b) % 4) % 4)
def send(addr, *args):
    tags = ","; body = b""
    for a in args:
        if isinstance(a, float): tags += "f"; body += struct.pack(">f", a)
        elif isinstance(a, int): tags += "i"; body += struct.pack(">i", a)
        elif isinstance(a, str): tags += "s"; body += pad4(a.encode() + b"\x00")
    s.sendto(pad4(addr.encode() + b"\x00") + pad4(tags.encode() + b"\x00") + body, ("127.0.0.1", 10023))
    time.sleep(0.4)
    try: s.recvfrom(4096)
    except socket.timeout: pass
for src in (0, 2, 1, 0, 1):
    send("/ch/01/config/source", src)
    time.sleep(1.5)
send("/ch/01/mix/st", 0); time.sleep(1.5)
send("/ch/01/mix/st", 1); time.sleep(1.5)
print("triggers done", flush=True)
EOF
wait $GDBPID
echo "=== hits ==="
grep -c '^\[' /mnt/d/x32/analysis/gdb_flip_out.txt
grep '^\[' /mnt/d/x32/analysis/gdb_flip_out.txt | head -40
