#!/bin/sh
echo "=== .rou files ==="
for f in local.rou aes50a.rou cardpb.rou aes50b.rou; do
  echo "--- $f"
  cat /mnt/d/x32/analysis/decrypted_413/libs/librout/$f
  echo
done
echo "=== X32.init ch/01 + main/st + bus/01 ==="
grep -n -E '^/ch/01 |^/main/st |^/main/m |^/bus/01 ' /mnt/d/x32/analysis/decrypted_413/prefs/X32.init | head -60
