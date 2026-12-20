#!/usr/bin/env bash
set -euo pipefail
DEST="$HOME/.local/xv6-prefix"
export PATH="$DEST/usr/bin:$HOME/.local/bin:$PATH"
export LD_LIBRARY_PATH="$DEST/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
# QEMU data files live in the prefix, not /usr/share.
export QEMU_DATA_DIR="$DEST/usr/share/qemu"
command -v qemu-system-riscv64
command -v riscv64-linux-gnu-gcc
command -v bc || echo "NO_BC"
command -v timeout
ROOT="/mnt/e/My Data/5th-semester/OS/Lab/Project"
echo "===== VERIFY PATCHES ====="
bash "$ROOT/scripts/verify_patches.sh" "$HOME/.cache/xv6-clean"
