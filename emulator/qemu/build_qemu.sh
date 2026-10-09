#!/bin/sh
# Build the patched QEMU used by the X32 emulator (run as root in WSL):
#   sh build_qemu.sh
# Produces /root/qemu/build/qemu-system-arm with the fsl_esdhc and fsl_cspi
# devices wired into the i.MX25 machine.
set -e

QEMU_DIR=/root/qemu
QEMU_VER=v10.0.0

if [ ! -d "$QEMU_DIR" ]; then
    git clone --depth 1 --branch "$QEMU_VER" https://github.com/qemu/qemu.git "$QEMU_DIR"
fi

cd "$QEMU_DIR"
if [ ! -f build/build.ninja ]; then
    ./configure --target-list=arm-softmmu \
        --disable-docs --disable-tools --disable-guest-agent \
        --disable-sdl --disable-gtk --disable-opengl \
        --disable-brlapi --disable-curl --disable-libssh --disable-capstone \
        --disable-werror
fi

python3 /mnt/d/x32/emulator/qemu/patch_qemu.py
python3 /mnt/d/x32/emulator/qemu/patch_cspi.py
python3 /mnt/d/x32/emulator/qemu/patch_fpga.py
python3 /mnt/d/x32/emulator/qemu/patch_gpio.py
python3 /mnt/d/x32/emulator/qemu/patch_dsp.py
python3 /mnt/d/x32/emulator/qemu/patch_panel.py
python3 /mnt/d/x32/emulator/qemu/patch_cspi_index.py
python3 /mnt/d/x32/emulator/qemu/patch_avic.py
ninja -C build -j"$(nproc)"
echo "built: $QEMU_DIR/build/qemu-system-arm"
