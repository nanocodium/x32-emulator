#!/bin/sh
# Safe git status (avoids PowerShell $ mangling). No LFS content ops.
cd /mnt/d/x32 || exit 1
export GIT_CONFIG_NOSYSTEM=0
git -c safe.directory=/mnt/d/x32 status --short > /tmp/st.txt 2>/tmp/sterr.txt
echo "exit=$?"
wc -l /tmp/st.txt
cat /tmp/sterr.txt
