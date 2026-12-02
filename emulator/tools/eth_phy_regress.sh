#!/bin/sh
# Regression: the LAN9118 vendor PHY registers used by the X32 firmware are
# implemented in the patched QEMU (no LOG_UNIMP warnings), and the guest
# still completes a full boot with user networking enabled.
#
# Portable: override FW/QEMU/X32EMU/WORK for non-WSL hosts, e.g.
#   FW=firmware/X32_Firmware_4.13.update \
#   QEMU=/tmp/opencode/qemu/build/qemu-system-arm \
#   X32EMU=emulator/build/x32emu WORK=/tmp/eth-regress \
#   sh emulator/tools/eth_phy_regress.sh
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
FW=${FW:-$ROOT/../firmware/X32_Firmware_4.13.update}
DEFAULT_QEMU=/root/qemu/build/qemu-system-arm
if [ ! -x "$DEFAULT_QEMU" ] && [ -x "${HOME}/qemu/build/qemu-system-arm" ]; then
    DEFAULT_QEMU="${HOME}/qemu/build/qemu-system-arm"
fi
QEMU=${QEMU:-$DEFAULT_QEMU}
X32EMU=${X32EMU:-$ROOT/build/x32emu}
WORK=${WORK:-$ROOT/run4/eth_regress}
SECS=${SECS:-55}

mkdir -p "$WORK"
cp "$ROOT/run/sd_core.img" "$WORK/sd.img"
rm -f "$WORK/qemu.log" "$WORK/serial.log" "$WORK/run.log"

"$X32EMU" run "$FW" --sd "$WORK/sd.img" --qemu "$QEMU" \
    --workdir "$WORK" --timeout "$SECS" --gui > "$WORK/run.log" 2>&1

echo "--- boot evidence ---"
grep -E 'FPGA ID|Restoring console status|fragments allocated|Board #13' \
    "$WORK/serial.log" || true
echo "--- unimplemented-device log ---"
if [ -s "$WORK/qemu.log" ]; then
    sort "$WORK/qemu.log" | uniq -c | sort -rn | head -10
else
    echo "(empty)"
fi

if grep -qi 'phy .*not implemented\|lan9118_phy.*not implemented' "$WORK/qemu.log"; then
    echo "FAIL: unimplemented PHY register access"
    exit 1
fi
if ! grep -q 'Board #13: EVALUATION' "$WORK/serial.log"; then
    echo "FAIL: guest did not reach full boot"
    exit 1
fi
echo "PASS: vendor PHY registers implemented, guest boot complete"
