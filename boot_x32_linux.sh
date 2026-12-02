#!/usr/bin/env bash
# Boot the complete Behringer X32 Linux emulator stack:
#   - Dual-SHARC DSP engine (Mix + FX ADSP-21371) with PulseAudio/PipeWire 48 kHz I/O
#   - Patched QEMU i.MX25 ARM926 guest running unmodified X32 firmware 4.13 (dcpapp.elf)
#   - Native SDL2 x32panel GUI connected over hardware UART2 (X32_SURFACE_SOCK) + VNC
#
# Usage:
#   ./boot_x32_linux.sh [options]
#
# Options:
#   --stop                 Stop any running X32 emulator / panel processes and exit
#   --rebuild              Force rebuild of x32emu, x32panel, and patched QEMU before booting
#   --no-panel             Boot headless without launching the SDL2 x32panel window
#   --out-tap main|monitor Select Main LR (default) or Monitor/Phones tap for host audio out
#   --list-audio           List available host audio devices and exit
set -euo pipefail

REPO_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
EMU_DIR="$REPO_DIR/emulator"
BUILD_DIR="$EMU_DIR/build"

export DISPLAY="${DISPLAY:-:0}"
export WAYLAND_DISPLAY="${WAYLAND_DISPLAY:-wayland-1}"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"

if [[ -z "${QEMU:-}" ]]; then
    if [[ -x "$HOME/qemu/build/qemu-system-arm" ]]; then
        QEMU="$HOME/qemu/build/qemu-system-arm"
    elif [[ -x "/root/qemu/build/qemu-system-arm" ]]; then
        QEMU="/root/qemu/build/qemu-system-arm"
    else
        QEMU="$HOME/qemu/build/qemu-system-arm"
    fi
fi
export QEMU
export X32_QEMU="$QEMU"

stop_existing() {
    pkill -f "$BUILD_DIR/x32panel" 2>/dev/null || true
    pkill -f "$BUILD_DIR/x32emu dsp-server" 2>/dev/null || true
    pkill -f "qemu-system-arm.*dcpapp.elf" 2>/dev/null || true
}

FORCE_REBUILD=0
PASS_ARGS=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        --stop)
            stop_existing
            echo "Stopped running X32 console processes."
            exit 0
            ;;
        --rebuild)
            FORCE_REBUILD=1
            shift
            ;;
        *)
            PASS_ARGS+=("$1")
            shift
            ;;
    esac
done

if [[ "$FORCE_REBUILD" -eq 1 || ! -x "$BUILD_DIR/x32emu" || ! -x "$BUILD_DIR/x32panel" ]]; then
    echo "Building x32emu and x32panel..."
    cmake -S "$EMU_DIR" -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build "$BUILD_DIR" -j"$(nproc)" --target x32emu x32panel
fi

if [[ "$FORCE_REBUILD" -eq 1 || ! -x "$QEMU" ]]; then
    QEMU_SRC="$(dirname -- "$(dirname -- "$QEMU")")"
    echo "Patching and building QEMU in $QEMU_SRC..."
    if [[ -d "$QEMU_SRC/.git" ]]; then
        git -C "$QEMU_SRC" checkout -- include/hw/char/imx_serial.h hw/char/imx_serial.c || true
        QEMU_DIR="$QEMU_SRC" python3 "$EMU_DIR/qemu/patch_panel.py"
        QEMU_DIR="$QEMU_SRC" python3 "$EMU_DIR/qemu/patch_uart_boards.py"
        ninja -C "$QEMU_SRC/build" qemu-system-arm
    else
        QEMU_DIR="$QEMU_SRC" sh "$EMU_DIR/qemu/build_qemu.sh"
    fi
fi

stop_existing
sleep 0.3

exec sh "$EMU_DIR/tools/run_x32_console.sh" \
    --panel \
    --audio-out "${AUDIO_OUT:-auto}" \
    --audio-in "${AUDIO_IN:-auto}" \
    --out-tap "${OUT_TAP:-main}" \
    "${PASS_ARGS[@]}"
