import sys

# Build SD variants with the decrypted DCP container placed at candidate
# factory/corefs offsets, to test whether the console-state node comes from
# storage content.

base = open(r"D:\x32\emulator\run\sd_base.img", "rb").read()
image = open(r"D:\x32\firmware\X32_Firmware_4.13.update", "rb").read()

# decrypted container: reuse the extracted 4.13 tree? The update is encrypted;
# instead use the DCP table with plaintext members rebuilt by dcp_tool? For this
# probe we use the *raw update* (its table is plaintext even if members are
# encrypted) and also a plaintext-rebuilt container if available.
import subprocess
import os

plain_path = r"D:\x32\emulator\run\corefs_plain.update"
if not os.path.exists(plain_path):
    # build plaintext container from the decrypted tree using dcp_tool? Not available
    # as a builder; fall back to raw update for the first probe.
    plain_path = None

candidates = {
    "part1": 0x00100000,  # 1 MB offset (partition 1 start = 2048*512)
    "part3": 0x04F00000,  # partition 3 start
}

for name, off in candidates.items():
    img = bytearray(base)
    payload = image[: min(len(image), len(img) - off)]
    img[off:off + len(payload)] = payload
    out = rf"D:\x32\emulator\run\sd_{name}.img"
    open(out, "wb").write(img)
    print(f"wrote {out} with update at 0x{off:08x} ({len(payload)} bytes)")
