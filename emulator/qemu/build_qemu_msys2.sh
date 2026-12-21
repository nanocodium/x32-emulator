#!/usr/bin/env bash
# Build the patched X32 QEMU ARM926 binary on Windows under MSYS2 MINGW64:
#   sh build_qemu_msys2.sh
# Prerequisites in MSYS2 MINGW64 shell:
#   pacman -S --needed mingw-w64-x86_64-gcc mingw-w64-x86_64-glib2 \
#     mingw-w64-x86_64-pixman mingw-w64-x86_64-libslirp mingw-w64-x86_64-zlib \
#     mingw-w64-x86_64-ninja mingw-w64-x86_64-python git
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "$0")" && pwd)"
QEMU_DIR="${QEMU_DIR:-$HOME/qemu-x32}"
export QEMU_DIR
QEMU_VER=v10.0.0

if [ ! -d "$QEMU_DIR" ]; then
    git clone --depth 1 --branch "$QEMU_VER" https://github.com/qemu/qemu.git "$QEMU_DIR"
fi

cd "$QEMU_DIR"
if [ ! -f build/build.ninja ]; then
    mkdir -p build
    ./configure --target-list=arm-softmmu \
        --disable-docs --disable-tools --disable-guest-agent \
        --disable-sdl --disable-gtk --disable-opengl --disable-vte \
        --disable-spice --disable-virglrenderer --disable-rutabaga-gfx \
        --disable-brlapi --disable-curl --disable-libssh --disable-capstone \
        --disable-rdma --disable-vde --disable-plugins \
        --enable-vnc --enable-slirp --disable-werror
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

NPROC=$(nproc 2>/dev/null || echo 4)
ninja -C build -j"$NPROC"
echo "built: $QEMU_DIR/build/qemu-system-arm.exe"
