#!/bin/sh
# Build the patched QEMU used by the X32 emulator:
#   sh build_qemu.sh
# Produces $QEMU_DIR/build/qemu-system-arm with fsl_esdhc, fsl_cspi, x32_fpga,
# x32_dsp, x32_panel, LAN9118 vendor PHY registers, and UART2/UART3 surface &
# expansion board responders wired into the i.MX25 machine.
set -e

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
if [ -z "$QEMU_DIR" ]; then
    if [ "$(uname -s)" = "Darwin" ]; then
        QEMU_DIR="${HOME}/qemu"
    else
        QEMU_DIR="/root/qemu"
    fi
fi
export QEMU_DIR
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

python3 "$SCRIPT_DIR/patch_qemu.py"
python3 "$SCRIPT_DIR/fix_qemu2.py"
python3 "$SCRIPT_DIR/patch_cspi.py"
python3 "$SCRIPT_DIR/patch_fpga.py"
python3 "$SCRIPT_DIR/patch_gpio.py"
python3 "$SCRIPT_DIR/patch_dsp.py"
python3 "$SCRIPT_DIR/patch_panel.py"
python3 "$SCRIPT_DIR/patch_cspi_index.py"
python3 "$SCRIPT_DIR/patch_avic.py"
python3 "$SCRIPT_DIR/patch_ramtrace.py"
python3 "$SCRIPT_DIR/patch_phy.py"
python3 "$SCRIPT_DIR/patch_uart_boards.py"
python3 "$SCRIPT_DIR/patch_rtc.py"
python3 "$SCRIPT_DIR/patch_usb.py"

NPROC=$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
ninja -C build -j"$NPROC"
echo "built: $QEMU_DIR/build/qemu-system-arm"
